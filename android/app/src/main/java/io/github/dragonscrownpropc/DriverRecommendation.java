// SPDX-License-Identifier: GPL-2.0-or-later
package io.github.dragonscrownpropc;

import java.util.Locale;

/**
 * The bundled driver Automatic prefers on one exact device, only where a hardware test of this game showed that the
 * system driver fails and the bundled one draws correctly. The model, the SoC and the Android API level must match, and
 * so must the GPU's Vulkan ids once a start has reported them. Every other device keeps the default Automatic order.
 * Plain Java, testable on a desktop JDK.
 */
final class DriverRecommendation {

    static final class Rule {
        final String manufacturer;
        final String model;
        final String soc;
        final int apiLevel;
        final long gpuVendor;
        final long gpuDevice;
        final String pinId;
        final String evidence;

        Rule(String manufacturer, String model, String soc, int apiLevel, long gpuVendor, long gpuDevice, String pinId,
             String evidence) {
            this.manufacturer = manufacturer;
            this.model = model;
            this.soc = soc;
            this.apiLevel = apiLevel;
            this.gpuVendor = gpuVendor;
            this.gpuDevice = gpuDevice;
            this.pinId = pinId;
            this.evidence = evidence;
        }
    }

    static final Rule[] RULES = {
        new Rule("realme", "RMX3630", "MT6789", 34, 0x13b5, 0x90930010L, "panvk-faux123",
                "realme RMX3630 with Android 14: PanVK Faux123 drew the game correctly, the system driver showed a black picture"),
    };

    /** The device as android.os.Build reports it; {@code gpu} is VulkanDriverStore.gpuIdentity (empty before a start). */
    static final class Device {
        final String manufacturer;
        final String model;
        final String soc;
        final int apiLevel;
        final String[] gpu;

        Device(String manufacturer, String model, String soc, int apiLevel, String[] gpu) {
            this.manufacturer = manufacturer == null ? "" : manufacturer;
            this.model = model == null ? "" : model;
            this.soc = soc == null ? "" : soc;
            this.apiLevel = apiLevel;
            this.gpu = gpu == null || gpu.length < 2 ? new String[] {"", ""} : gpu;
        }
    }

    private DriverRecommendation() {}

    /** The rule for this device, or null. */
    static Rule find(Device device) {
        for (Rule rule : RULES) if (matches(rule, device)) return rule;
        return null;
    }

    static boolean matches(Rule rule, Device device) {
        if (!rule.manufacturer.equalsIgnoreCase(device.manufacturer.trim())) return false;
        if (!rule.model.equalsIgnoreCase(device.model.trim())) return false;
        if (!rule.soc.equalsIgnoreCase(device.soc.trim())) return false;
        if (rule.apiLevel != device.apiLevel) return false;
        boolean gpuUnknown = device.gpu[0].isEmpty() && device.gpu[1].isEmpty();
        // Before the first start the SoC alone names the GPU: each SoC of the table has one GPU model.
        return gpuUnknown || (hex(device.gpu[0]) == rule.gpuVendor && hex(device.gpu[1]) == rule.gpuDevice);
    }

    private static long hex(String text) {
        String value = text.trim().toLowerCase(Locale.ROOT);
        if (value.startsWith("0x")) value = value.substring(2);
        try {
            return value.isEmpty() ? -1 : Long.parseLong(value, 16);
        } catch (NumberFormatException e) {
            return -1;
        }
    }
}
