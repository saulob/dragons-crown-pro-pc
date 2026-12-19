// SPDX-License-Identifier: GPL-2.0-or-later
package io.github.dragonscrownpropc;

import java.util.List;
import java.util.Locale;

/**
 * The bundled driver Automatic prefers, only where a hardware test of this game showed that the system driver fails and
 * the bundled one draws correctly. Either one exact device (the model, the SoC and the Android API level must match, and
 * so must the GPU's Vulkan ids once a start has reported them), or the Adreno models a bundled driver names in its
 * descriptor (auto-gpus) on an Android version it runs on. Every other device keeps the default Automatic order.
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

        Rule(String pinId, String evidence) {
            this("", "", "", 0, 0, 0, pinId, evidence);
        }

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
        final int adrenoModel;

        Device(String manufacturer, String model, String soc, int apiLevel, String[] gpu) {
            this(manufacturer, model, soc, apiLevel, gpu, 0);
        }

        /** {@code adrenoModel}: the Adreno model of the KGSL chip id or the GPU name (830), 0 when unknown. */
        Device(String manufacturer, String model, String soc, int apiLevel, String[] gpu, int adrenoModel) {
            this.manufacturer = manufacturer == null ? "" : manufacturer;
            this.model = model == null ? "" : model;
            this.soc = soc == null ? "" : soc;
            this.apiLevel = apiLevel;
            this.gpu = gpu == null || gpu.length < 2 ? new String[] {"", ""} : gpu;
            this.adrenoModel = adrenoModel;
        }
    }

    private DriverRecommendation() {}

    /** The rule for this exact device, or null. */
    static Rule find(Device device) {
        for (Rule rule : RULES) if (matches(rule, device)) return rule;
        return null;
    }

    /** The rule for this exact device, else the bundled driver whose descriptor names this Adreno model, or null. */
    static Rule find(Device device, List<DriverPackage.Pin> pins) {
        Rule exact = find(device);
        if (exact != null) return exact;
        if (device.adrenoModel <= 0) return null;
        String model = Integer.toString(device.adrenoModel);
        for (DriverPackage.Pin pin : pins) {
            if (!pin.role.equals("extra") || pin.family != DriverPackage.Family.TURNIP || device.apiLevel < pin.minApi) continue;
            for (String named : pin.autoGpus.split("\\s+")) {
                if (named.equals(model)) {
                    return new Rule(pin.id, "Adreno " + model + " with Android API " + pin.minApi + " or newer: " + pin.name + " "
                            + pin.version + " replaces the system driver, reported to draw solid-colour triangles over translucent layers");
                }
            }
        }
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
