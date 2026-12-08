// SPDX-License-Identifier: GPL-2.0-or-later
package io.github.dragonscrownpropc;

import android.view.Surface;

/** The JNI surface of libdcp_android.so (android/native/jni_bridge.cpp); used only in the ":native" worker process. */
final class NativeBridge {
    private static String loadError;

    static {
        try {
            System.loadLibrary("dcp_android");
        } catch (UnsatisfiedLinkError e) {
            loadError = e.getMessage() == null ? "UnsatisfiedLinkError" : e.getMessage();
        }
    }

    private NativeBridge() {}

    /** Null when the native library loaded; otherwise why it did not. */
    static String loadError() {
        return loadError;
    }

    /** Appends the native log to the launcher's session log file and installs fault logging (once); returns the path. */
    static native String nativeInit(String logFile);
    static native void nativeLog(String text);
    static native String nativeBuildInfo();
    /** The build fingerprint compiled into the library; BuildConfig.DCP_BUILD_FINGERPRINT when both come from one build. */
    static native String nativeBuildFingerprint();
    static native String nativeDeviceReport(String storageDir);
    /** Initializes the guest CPU backend (FEXCore on arm64) and returns its status line. */
    static native String nativeCpuStatus();
    /** Runs the synthetic x86-64 self-tests on the calling thread. */
    static native String nativeRunSelfTest();
    /** {verdict, full report}. */
    static native String[] nativeVulkanProbe();
    /** The guest memory manager (src/runtime_memory.c) through the game's memory imports; guest code touches the memory. */
    static native String nativeMemorySelfTest();
    /**
     * This process's Vulkan driver (VulkanDriverStore); before any Vulkan use. The reason of the choice, prefixed with
     * "NOT APPLIED: " when the process already loaded a driver from another selection.
     */
    static native String nativeVulkanDriver(String request, String hookDir, String[] bundled, String generations,
            String[] imported);
    static native String nativeVulkanDriverReport();
    /** A gamepad key; true when it maps to a PS4 button. */
    static native boolean nativePadKey(int keyCode, boolean down);
    static native void nativePadAxes(float lx, float ly, float rx, float ry, float l2, float r2, float hatX, float hatY);
    static native void nativePadConnected(boolean connected);
    /**
     * The on-screen controller's state, kept apart from the gamepad's: buttons are PS4 bits, touchpad 0 (none), 1 (left
     * click) or 2 (right click), a stick axis is -1 while no finger holds that stick.
     */
    static native void nativePadVirtual(int buttons, int touchpad, int lx, int ly, int rx, int ry, int l2, int r2);
    /** Whether on-screen controls stand for player 1's controller. */
    static native void nativePadVirtualEnabled(boolean enabled);
    static final int TOUCH_DOWN = 0;
    static final int TOUCH_MOVE = 1;
    static final int TOUCH_UP = 2;
    static final int TOUCH_CANCEL = 3;
    static final int TOUCH_CANCEL_ALL = 4;
    /** A finger on the game picture, as the PS4 touchpad; x and y are fractions of the surface. */
    static native void nativePadTouch(int action, int finger, float x, float y, long timeNs);
    /** Releases everything held: the on-screen controls, the touch surface and the gamepad. */
    static native void nativePadRelease();
    static native String nativeGameCheck(String gameDir);
    /** The loader's steps up to the entry point on the installed build; never executes game code. */
    static native String nativeGameLoadCheck(String gameDir);
    static native String nativeGameBoot(String gameDir);
    /** From any thread: asks a running game boot to stop cooperatively. */
    static native void nativeCancelGameBoot();
    /** The game screen's surface, or null after surfaceDestroyed; false when the renderer did not let go in time. */
    static native boolean nativeGameSurface(Surface surface);
    static native void nativeGameSurfaceVisible(boolean visible);
    /** Guest flips presented so far; 0 without the video core. */
    static native long nativeGameFrames();

    /** Called on the installing thread. */
    interface InstallListener {
        void stage(int number, String text);
        void source(String text);
        void file(String path);
        void progress(long done, long total);
    }

    /**
     * Installs a package read through {@code fd} (when not negative) or the folder {@code source} into {@code gameDir}
     * with the desktop installer; {outcome ("installed", "already installed", "cancelled" or "failed"), report, source
     * summary}. {@code reinstall} installs in full even when the package's build is the active, ready one.
     */
    static native String[] nativeInstallGame(int fd, String name, String source, String gameDir, boolean prepared,
                                             boolean reinstall, InstallListener listener);
    /** From any thread: the running install or benchmark stops at its next block and removes its staging folders. */
    static native void nativeCancelInstall();
    static native String nativeInstalledGameInfo(String gameDir);
    /** Bounded storage benchmark in an isolated temp folder under {@code gameDir}. */
    static native String nativeStorageBenchmark(String gameDir);
    /** Bounded PKG extraction benchmark reading {@code fd} into an isolated temp folder under {@code gameDir}. */
    static native String nativePkgBenchmark(int fd, String name, String gameDir);
    /** Starts the smoke test's render thread; it renders once a surface is set and the activity is visible. */
    static native boolean nativeSmokeStart();
    /** The current surface, or null after surfaceDestroyed; false when the renderer did not let go in time. */
    static native boolean nativeSmokeWindow(Surface surface);
    static native void nativeSmokeVisible(boolean visible);
    /** "running" or "done" on the first line, then the current summary. Never blocks. */
    static native String nativeSmokeStatus();
    static native String nativeSmokeStop();
}
