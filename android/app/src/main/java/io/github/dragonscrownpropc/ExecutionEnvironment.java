// SPDX-License-Identifier: GPL-2.0-or-later
package io.github.dragonscrownpropc;

import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.InputStream;

/**
 * Whether this package's native code runs on matching hardware or through a native bridge (an ARM64 library loaded
 * into an x86-64 process, as Houdini or libndk_translation do).
 *
 * The evidence is the process itself: the Java VM is never translated, so its architecture and the ELF machine of
 * /proc/self/exe name the real CPU. Manufacturer, model, Build.SUPPORTED_ABIS and uname are not used: translators
 * report simulated ARM hardware through them.
 */
final class ExecutionEnvironment {
    enum Kind {
        ARM64_NATIVE("ARM64 Android device (native)"),
        X86_64_NATIVE("x86-64 Android (native development package)"),
        ARM64_TRANSLATED("ARM64 package translated on an x86 Android system (native bridge)"),
        UNKNOWN("unknown execution environment");

        final String label;

        Kind(String label) {
            this.label = label;
        }
    }

    static final int EM_386 = 3;
    static final int EM_ARM = 40;
    static final int EM_X86_64 = 62;
    static final int EM_AARCH64 = 183;

    private ExecutionEnvironment() {}

    /** The ELF e_machine of {@code file}, or -1 when it is not a readable little-endian ELF file. */
    static int elfMachine(File file) {
        byte[] header = new byte[20];
        try (InputStream in = new FileInputStream(file)) {
            int read = 0;
            while (read < header.length) {
                int n = in.read(header, read, header.length - read);
                if (n <= 0) return -1;
                read += n;
            }
        } catch (IOException | SecurityException e) {
            return -1;
        }
        if (header[0] != 0x7f || header[1] != 'E' || header[2] != 'L' || header[3] != 'F' || header[5] != 1) return -1;
        return (header[18] & 0xff) | (header[19] & 0xff) << 8;
    }

    /** "arm64", "x86_64", "x86", "arm" or "" for an os.arch value. */
    static String vmFamily(String osArch) {
        if (osArch == null) return "";
        switch (osArch) {
            case "aarch64": case "arm64": return "arm64";
            case "x86_64": case "amd64": return "x86_64";
            case "x86": case "i386": case "i486": case "i586": case "i686": return "x86";
            default: return osArch.startsWith("armv") ? "arm" : "";
        }
    }

    static String machineFamily(int machine) {
        switch (machine) {
            case EM_AARCH64: return "arm64";
            case EM_X86_64: return "x86_64";
            case EM_386: return "x86";
            case EM_ARM: return "arm";
            default: return "";
        }
    }

    /**
     * @param packagedAbi the ABI this package was built for (arm64-v8a or x86_64)
     * @param osArch      System.getProperty("os.arch") in this process
     * @param exeMachine  {@link #elfMachine} of /proc/self/exe, -1 when unreadable
     */
    static Kind classify(String packagedAbi, String osArch, int exeMachine) {
        String vm = vmFamily(osArch);
        String exe = machineFamily(exeMachine);
        if (!vm.isEmpty() && !exe.isEmpty() && !vm.equals(exe)) return Kind.UNKNOWN;
        String host = !exe.isEmpty() ? exe : vm;
        if (host.isEmpty()) return Kind.UNKNOWN;
        if ("arm64-v8a".equals(packagedAbi)) {
            if (host.equals("arm64")) return Kind.ARM64_NATIVE;
            if (host.equals("x86_64") || host.equals("x86")) return Kind.ARM64_TRANSLATED;
        } else if ("x86_64".equals(packagedAbi) && host.equals("x86_64")) {
            return Kind.X86_64_NATIVE;
        }
        return Kind.UNKNOWN;
    }

    static String report(String packagedAbi, String osArch, int exeMachine) {
        Kind kind = classify(packagedAbi, osArch, exeMachine);
        StringBuilder text = new StringBuilder();
        text.append("execution environment: ").append(kind.label).append('\n');
        text.append("  evidence: package ").append(packagedAbi).append(", Java VM ").append(osArch)
                .append(", /proc/self/exe ").append(exeMachine < 0 ? "unreadable" : "ELF machine " + exeMachine);
        String exe = machineFamily(exeMachine);
        if (!exe.isEmpty()) text.append(" (").append(exe).append(')');
        text.append('\n');
        if (kind == Kind.ARM64_TRANSLATED) {
            text.append("  WARNING: ARM64 code here runs through the system's ARM translator, not on an ARM CPU.\n")
                .append("  FEXCore (a JIT) inside a translator is unsupported and crashed on BlueStacks/Houdini.\n")
                .append("  Use the x86-64 development package on this system: tools/build-android.ps1 -Abi x86_64\n");
        }
        return text.toString();
    }
}
