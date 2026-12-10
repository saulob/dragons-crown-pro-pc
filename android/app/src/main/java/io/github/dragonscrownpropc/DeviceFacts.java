// SPDX-License-Identifier: GPL-2.0-or-later
package io.github.dragonscrownpropc;

import android.app.ActivityManager;
import android.content.Context;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.os.Build;
import android.util.DisplayMetrics;
import android.view.Display;

import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Paths;
import java.util.LinkedHashMap;
import java.util.Locale;
import java.util.Map;

/**
 * The "[device]" lines of a session log, which the Bug Report shows. Only what describes the hardware and software:
 * never serial numbers, IMEI, phone numbers, advertising or account identifiers. A value the system does not expose is
 * written as unavailable, never guessed.
 */
final class DeviceFacts {
    static final String SOURCE = "device";
    private static final String UNAVAILABLE = "not reported by the system";

    private DeviceFacts() {}

    static String collect(Context context, Display display) {
        StringBuilder out = new StringBuilder();
        out.append("Android ").append(Build.VERSION.RELEASE).append(" (API ").append(Build.VERSION.SDK_INT)
                .append("), security patch ").append(text(Build.VERSION.SECURITY_PATCH)).append('\n');
        out.append("device: ").append(text(Build.MANUFACTURER)).append(' ').append(text(Build.MODEL)).append('\n');
        out.append("ABIs: ").append(String.join(", ", Build.SUPPORTED_ABIS)).append(", APK ABI ")
                .append(BuildConfig.DCP_NATIVE_ABI).append('\n');
        out.append("SoC: ").append(soc()).append('\n');
        out.append("CPU cores: ").append(Runtime.getRuntime().availableProcessors()).append('\n');
        out.append("GPU hardware: ").append(gpuHardware())
                .append(" (the Vulkan driver may report another name; see the GPU lines)\n");
        out.append("memory: ").append(memory(context)).append('\n');
        out.append("display: ").append(display(context, display)).append('\n');
        out.append("APK: ").append(apk(context)).append(", build ").append(BuildConfig.DCP_BUILD_FINGERPRINT).append('\n');
        return out.toString();
    }

    /**
     * The same facts as fields of a Share Device Diagnostics report ({@link DeviceReport}); a value the system does not
     * expose is left out. Exact free memory, density and the security patch level are not part of it.
     */
    static Map<String, Object> values(Context context, Display display) {
        Map<String, Object> out = new LinkedHashMap<>();
        put(out, "android", Build.VERSION.RELEASE);
        out.put("api", Build.VERSION.SDK_INT);
        put(out, "manufacturer", Build.MANUFACTURER);
        put(out, "model", Build.MODEL);
        if (Build.VERSION.SDK_INT >= 31) {
            put(out, "soc_manufacturer", Build.SOC_MANUFACTURER);
            put(out, "soc_model", Build.SOC_MODEL);
        }
        if (Build.SUPPORTED_ABIS.length > 0) put(out, "abi", Build.SUPPORTED_ABIS[0]);
        out.put("cores", Runtime.getRuntime().availableProcessors());
        ActivityManager manager = context.getSystemService(ActivityManager.class);
        if (manager != null) {
            ActivityManager.MemoryInfo info = new ActivityManager.MemoryInfo();
            manager.getMemoryInfo(info);
            if (info.totalMem > 0) out.put("ram_mib", info.totalMem >> 20);
        }
        String gpu = kgslModel();
        if (gpu != null) out.put("gpu_hardware", gpu);
        if (display != null) {
            Display.Mode mode = display.getMode();
            out.put("display_width", mode.getPhysicalWidth());
            out.put("display_height", mode.getPhysicalHeight());
            out.put("refresh_hz", Math.round(mode.getRefreshRate()));
        }
        return out;
    }

    private static void put(Map<String, Object> out, String key, String value) {
        if (!UNAVAILABLE.equals(text(value))) out.put(key, value.trim());
    }

    private static String text(String value) {
        return value == null || value.trim().isEmpty() || Build.UNKNOWN.equals(value) ? UNAVAILABLE : value.trim();
    }

    private static String soc() {
        if (Build.VERSION.SDK_INT < 31) return UNAVAILABLE + " before Android 12; hardware " + text(Build.HARDWARE);
        String manufacturer = text(Build.SOC_MANUFACTURER);
        String model = text(Build.SOC_MODEL);
        if (manufacturer.equals(UNAVAILABLE) && model.equals(UNAVAILABLE)) return UNAVAILABLE;
        return manufacturer + " " + model;
    }

    /** Adreno's kernel driver names the GPU; other vendors (and stricter SELinux policies) do not expose it. */
    private static String gpuHardware() {
        String model = kgslModel();
        return model != null ? model + " (kgsl)" : UNAVAILABLE;
    }

    private static String kgslModel() {
        try {
            String model = new String(Files.readAllBytes(Paths.get("/sys/class/kgsl/kgsl-3d0/gpu_model")),
                    StandardCharsets.US_ASCII).trim();
            if (!model.isEmpty() && model.length() < 64) return model;
        } catch (IOException | RuntimeException ignored) {
            // not readable on this device
        }
        return null;
    }

    private static String memory(Context context) {
        ActivityManager manager = context.getSystemService(ActivityManager.class);
        if (manager == null) return UNAVAILABLE;
        ActivityManager.MemoryInfo info = new ActivityManager.MemoryInfo();
        manager.getMemoryInfo(info);
        return String.format(Locale.ROOT, "total %d MiB, available %d MiB, low-memory threshold %d MiB%s, %s class %d MiB",
                info.totalMem >> 20, info.availMem >> 20, info.threshold >> 20, info.lowMemory ? " (LOW NOW)" : "",
                manager.isLowRamDevice() ? "low-RAM device," : "app memory", manager.getLargeMemoryClass());
    }

    private static String display(Context context, Display display) {
        if (display == null) return UNAVAILABLE;
        Display.Mode mode = display.getMode();
        float highest = 0;
        for (Display.Mode m : display.getSupportedModes()) highest = Math.max(highest, m.getRefreshRate());
        DisplayMetrics metrics = context.getResources().getDisplayMetrics();
        return String.format(Locale.ROOT, "%dx%d at %.1f Hz (up to %.1f Hz), %d dpi, density %.2f", mode.getPhysicalWidth(),
                mode.getPhysicalHeight(), mode.getRefreshRate(), highest, metrics.densityDpi, metrics.density);
    }

    private static String apk(Context context) {
        try {
            PackageInfo info = context.getPackageManager().getPackageInfo(context.getPackageName(), 0);
            return info.versionName + " (" + info.getLongVersionCode() + ")";
        } catch (PackageManager.NameNotFoundException e) {
            return UNAVAILABLE;
        }
    }
}
