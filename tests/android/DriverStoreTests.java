// SPDX-License-Identifier: GPL-2.0-or-later
// Headless tests of the GPU driver choice, its crash recovery and the launcher's catalog (DriverSelection, DriverHealth,
// DriverCatalog, the Device Diagnostics driver fields). Run by AndroidDiagnosticsTests in its scratch directory.
package io.github.dragonscrownpropc;

import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

final class DriverStoreTests {
    private static final int GAME_PID = 4242;

    private DriverStoreTests() {}

    private static void check(boolean ok, String what) {
        AndroidDiagnosticsTests.check(ok, "driver store: " + what);
    }

    static void run(File dir) throws Exception {
        if (!dir.mkdirs()) throw new IOException("cannot create " + dir);
        selection(new File(dir, "selection"));
        recovery(new File(dir, "recovery"));
        timeouts(new File(dir, "timeouts"));
        confirmation(new File(dir, "confirmation"));
        fatalStops(new File(dir, "fatal-stops"));
        kills(new File(dir, "kills"));
        ratings(new File(dir, "ratings"));
        recommendations();
        adrenoAutoSelection(new File(dir, "adreno-auto"));
        memoryModes(new File(dir, "memory"));
        catalog(new File(dir, "catalog"));
        bundledStates(new File(dir, "bundled-states"));
        retroidPocket6(new File(dir, "retroid-pocket-6"));
        reportFields();
    }

    private static void write(File file, String text) throws IOException {
        Files.write(file.toPath(), text.getBytes(StandardCharsets.UTF_8));
    }

    private static void attempt(File root, String key, String stage, int pid) throws IOException {
        if (!root.isDirectory() && !root.mkdirs()) throw new IOException("cannot create " + root);
        write(new File(root, DriverHealth.ATTEMPT), "key=" + key + "\nsource=bundled\nfamily=turnip\nname=Mesa Turnip 26.3.1\n"
                + "library=vulkan.turnip.so\nstage=" + stage + "\nreason=\npid=" + pid + "\nstarted=1\n");
    }

    private static void selection(File root) throws IOException {
        List<String> none = Collections.emptyList();
        List<String> installed = Arrays.asList("Turnip-0123456789ab");
        check(DriverSelection.parse(null, none).request.equals("auto") && DriverSelection.parse("", none).request.equals("auto"),
                "nothing saved is Automatic");
        check(DriverSelection.parse("vendor\n", none).request.equals("system"), "the early vendor key is the system driver");
        check(DriverSelection.parse("bogus\nx\n", none).request.equals("auto"), "an unknown choice is Automatic");
        DriverSelection migrated = DriverSelection.parse("turnip\nTurnip-0123456789ab\n", installed);
        check(migrated.request.equals("custom") && migrated.packageId.equals("Turnip-0123456789ab"),
                "2.0.0's Turnip choice with an installed import keeps using that import");
        check(DriverSelection.parse("turnip\nTurnip-0123456789ab\n", none).equals(new DriverSelection("turnip", "")),
                "2.0.0's Turnip choice without its import is the bundled Turnip");
        check(DriverSelection.parse("turnip\n\nv2\n", installed).request.equals("turnip"),
                "a 2.1.0 bundled Turnip choice is not read as an import");
        check(DriverSelection.parse("custom\ngone-0123456789ab\nv2\n", installed).request.equals("auto"),
                "a removed import is Automatic again");
        check(DriverSelection.parse("turnip-legacy\n\nv2\n", none).request.equals("turnip-legacy"), "Turnip Legacy persists");
        check(DriverSelection.parse("extra\npanvk-kbase\nv2\n", none).equals(new DriverSelection("extra", "panvk-kbase")),
                "a bundled driver chosen by hand persists by its descriptor id, with no import installed");
        check(DriverSelection.parse("extra\n\nv2\n", none).request.equals("auto"), "a bundled choice without an id is Automatic");
        check(DriverSelection.parse("system\npanvk-kbase\nv2\n", none).packageId.isEmpty(), "only named choices keep an id");

        DriverSelection chosen = new DriverSelection("custom", "Turnip-0123456789ab");
        chosen.write(root);
        check(DriverSelection.read(root, installed).equals(chosen), "the choice persists");
        DriverSelection extra = new DriverSelection("extra", "panvk-jimvulkan");
        extra.write(root);
        check(DriverSelection.read(root, installed).equals(extra), "a bundled choice by hand persists across starts");
        new DriverSelection("system", "").write(root);
        check(DriverSelection.read(root, installed).request.equals("system"), "a new choice replaces the saved file");
        String[] files = root.list();
        check(files != null && files.length == 1, "the choice leaves no temporary file");
    }

    private static void recovery(File root) throws IOException {
        String key = "bundled:Turnip-0123456789ab";
        attempt(root, key, "loading", GAME_PID);
        check(DriverHealth.settle(root, null, pid -> true, 10) == null && DriverHealth.attempt(root) != null,
                "a start still running is left alone");
        String failure = DriverHealth.settle(root, null, pid -> false, 10);
        check(failure != null && failure.contains("while it was being loaded"), "a process that died loading the driver failed");
        check(DriverHealth.blocked(root).equals(key + "\n") && DriverHealth.attempt(root) == null,
                "the failed driver is passed to the policy and the start record is closed");
        check(DriverHealth.settle(root, null, pid -> false, 11) == null && DriverHealth.record(root).failures.size() == 1,
                "nothing is retried or recorded again: no loop");

        attempt(root, key, "failed", GAME_PID);
        check(DriverHealth.settle(root, new DriverHealth.Ending(GAME_PID, false, ""), pid -> false, 12) != null,
                "a load error is a failure even when the process ended normally");
        check(DriverHealth.record(root).failures.size() == 1, "a driver is recorded once");

        attempt(root, "custom:PanVK-0123456789ab", "instance", GAME_PID);
        check(DriverHealth.settle(root, new DriverHealth.Ending(GAME_PID, false, "The game ended."), pid -> false, 13) == null,
                "a normal end after the instance came up is not a driver failure");
        attempt(root, "custom:PanVK-0123456789ab", "instance", GAME_PID);
        check(DriverHealth.settle(root, new DriverHealth.Ending(7, true, "crash"), pid -> false, 14) == null,
                "another process's ending does not blame this start");
        attempt(root, "custom:PanVK-0123456789ab", "instance", GAME_PID);
        check(DriverHealth.settle(root, new DriverHealth.Ending(GAME_PID, true, "VkDevice creation failed: VK_ERROR_INITIALIZATION_FAILED"),
                pid -> false, 15) != null, "a failed Vulkan device creation is a driver failure");

        attempt(root, "custom:Other-0123456789ab", "device", GAME_PID);
        check(DriverHealth.settle(root, new DriverHealth.Ending(GAME_PID, true, "low memory kill"), pid -> false, 16) == null,
                "after the device exists, an unrelated crash does not blame the driver");
        attempt(root, "custom:Other-0123456789ab", "device", GAME_PID);
        check(DriverHealth.settle(root, new DriverHealth.Ending(GAME_PID, true, "SIGSEGV\n#00 pc 0x1234 vulkan.turnip.so"),
                pid -> false, 17) != null, "a crash inside the driver library blames it");
        attempt(root, "custom:Other2-0123456789ab", "device", GAME_PID);
        check(DriverHealth.settle(root, new DriverHealth.Ending(GAME_PID, true, "vkQueueSubmit: VK_ERROR_DEVICE_LOST"),
                pid -> false, 18) != null, "a lost device during start blames the driver");

        attempt(root, "system", "loading", GAME_PID);
        check(DriverHealth.settle(root, null, pid -> false, 19) == null, "the system driver is never blocked");

        DriverHealth.retry(root, key);
        check(!DriverHealth.blocked(root).contains(key), "Retry clears the failure; the choice was never changed");
        DriverHealth.forget(root, "custom:PanVK-0123456789ab");
        check(!DriverHealth.blocked(root).contains("PanVK"), "a removed package leaves no failure behind");
        for (int i = 0; i < 20; i++) {
            attempt(root, "custom:many-" + i, "failed", GAME_PID);
            DriverHealth.settle(root, null, pid -> false, 100 + i);
        }
        check(DriverHealth.record(root).failures.size() == 16, "the record is bounded");
    }

    private static void timeouts(File root) throws IOException {
        attempt(root, "bundled:t-1", "device", GAME_PID);
        String failure = DriverHealth.settle(root, new DriverHealth.Ending(GAME_PID, true,
                "no frame was presented within 180 s"), pid -> false, 1);
        check(failure != null && DriverHealth.blocked(root).contains("bundled:t-1"),
                "a start that presented no frame in time blames the driver");
        attempt(root, "bundled:t-2", "device", 0);
        check(DriverHealth.settle(root, new DriverHealth.Ending(0, true, "The boot did not stop in time"), pid -> false, 2) == null,
                "a stuck boot without a driver sign is not a driver failure");
    }

    private static void confirmation(File root) throws IOException {
        String key = "custom:Turnip-0123456789ab";
        attempt(root, key, "failed", GAME_PID);
        DriverHealth.settle(root, null, pid -> false, 1);
        attempt(root, key, "device", GAME_PID);
        check(!DriverHealth.succeeded(root, 1, "1.3.0", "Adreno 642L"), "another process cannot confirm a start");
        check(DriverHealth.succeeded(root, GAME_PID, "1.3.0", "Adreno 642L"), "the first frame confirms the driver");
        DriverHealth.Record record = DriverHealth.record(root);
        check(record.lastPresented.equals(key) && record.failure(key) == null && DriverHealth.attempt(root) == null
                && Arrays.equals(record.seen.get(key), new String[] {"1.3.0", "Adreno 642L"}),
                "the last driver that presented is kept and its old failure forgotten");
        check(record.rating(key).isEmpty(), "a first frame is not a confirmation of the picture");
        DriverHealth.forget(root, key);
        check(DriverHealth.record(root).lastPresented.isEmpty(), "removing the last driver that presented forgets it");
    }

    private static void fatalAttempt(File root, String key, int pid) throws IOException {
        if (!root.isDirectory() && !root.mkdirs()) throw new IOException("cannot create " + root);
        write(new File(root, DriverHealth.ATTEMPT), "key=" + key + "\nsource=extra\nfamily=panvk\nname=PanVK Kbase 26.3.1\n"
                + "library=libvulkan_panfrost.so\nstage=fatal\nreason=GPU library assertion failed\npid=" + pid
                + "\nstarted=1\n");
    }

    // Realme 10, log 008: the swapchain assertion ended the process with EXIT_SELF status 23 before any frame.
    private static void fatalStops(File root) throws IOException {
        String key = "extra:Mesa_PanVK_26_3_0_devel_795ca7ff-7e2e9987bbeb";
        new DriverSelection("extra", "panvk-kbase").write(root);
        fatalAttempt(root, key, GAME_PID);
        String failure = DriverHealth.settle(root, new DriverHealth.Ending(GAME_PID, true, false,
                "game ended: without a result\nexit self, status 23"), pid -> false, 1);
        check(failure != null && failure.contains("fatal GPU error before the first frame")
                && failure.contains("GPU library assertion failed"), "EXIT_SELF status 23 after a fatal GPU stop blocks the driver");
        check(DriverHealth.blocked(root).equals(key + "\n"), "the fatal stop blocks exactly the loaded package");
        check(DriverSelection.read(root, Collections.emptyList()).equals(new DriverSelection("extra", "panvk-kbase")),
                "the player's choice is kept after a fatal stop");
        fatalAttempt(root, key, GAME_PID);
        check(DriverHealth.settle(root, null, pid -> false, 2) != null, "a fatal stop is a failure when the exit record is missing");
        fatalAttempt(root, key, GAME_PID);
        check(DriverHealth.settle(root, new DriverHealth.Ending(GAME_PID, false, true, "signaled, status 9"), pid -> false, 3) != null,
                "a fatal stop is a failure whatever ended the process afterwards");
        check(DriverHealth.record(root).failures.size() == 1, "repeated fatal stops keep one record");
        DriverHealth.retry(root, key);
        check(DriverHealth.blocked(root).isEmpty() && DriverSelection.read(root, Collections.emptyList()).request.equals("extra"),
                "Retry clears the fatal stop and keeps the choice");
        attempt(root, "custom:Kbase-0123456789ab", "device", GAME_PID);
        check(DriverHealth.settle(root, new DriverHealth.Ending(GAME_PID, true, false, "exit self, status 23"), pid -> false, 4) == null,
                "status 23 without the native fatal record (a guest stop) does not blame the driver");
    }

    private static SessionOutcome.Exit exit(int reason, int status) {
        SessionOutcome.Exit exit = new SessionOutcome.Exit();
        exit.reason = reason;
        exit.status = status;
        return exit;
    }

    private static void kills(File root) throws IOException {
        check(SessionOutcome.killed(exit(SessionOutcome.REASON_SIGNALED, 9))
                && SessionOutcome.killed(exit(SessionOutcome.REASON_LOW_MEMORY, 0))
                && SessionOutcome.killed(exit(SessionOutcome.REASON_USER_REQUESTED, 0))
                && SessionOutcome.killed(exit(SessionOutcome.REASON_OTHER, 0)), "kills from outside");
        check(!SessionOutcome.killed(exit(SessionOutcome.REASON_SIGNALED, 11))
                && !SessionOutcome.killed(exit(SessionOutcome.REASON_EXIT_SELF, 23))
                && !SessionOutcome.killed(exit(SessionOutcome.REASON_CRASH_NATIVE, 6)) && !SessionOutcome.killed(null),
                "crashes and own exits are not kills");
        String key = "extra:PanVK-0123456789ab";
        attempt(root, key, "instance", GAME_PID);
        check(DriverHealth.settle(root, new DriverHealth.Ending(GAME_PID, true, true, "signaled, status 9"), pid -> false, 1) == null,
                "a SIGKILL alone while the device is created does not block the driver");
        attempt(root, key, "loading", GAME_PID);
        check(DriverHealth.settle(root, new DriverHealth.Ending(GAME_PID, true, true, "user requested"), pid -> false, 2) == null,
                "the player closing the game while the driver loads does not block it");
        attempt(root, key, "device", GAME_PID);
        check(DriverHealth.settle(root, new DriverHealth.Ending(GAME_PID, false, false, "The game ended."), pid -> false, 3) == null,
                "a normal end blocks nothing");
        attempt(root, key, "device", GAME_PID);
        check(DriverHealth.settle(root, new DriverHealth.Ending(GAME_PID, true, true,
                "no frame was presented within 180 s\nsignaled, status 9"), pid -> false, 4) != null,
                "the first-frame timeout still blocks the driver although its process is then killed");
    }

    private static void ratings(File root) throws IOException {
        String jim = "extra:PanVK_Mali_Bifrost_and_Valhall__kbase___-7e97db4d79d8";
        String faux = "extra:PanVK_faux123_universal_v2_0_0-8f22191c2068";
        if (!root.mkdirs()) throw new IOException("cannot create " + root);
        write(new File(root, DriverHealth.HEALTH), "last_good\t" + jim + "\nlast_good_name\tPanVK JimVulkan r10\n");
        DriverHealth.Record legacy = DriverHealth.record(root);
        check(legacy.lastPresented.equals(jim) && legacy.lastPresentedName.equals("PanVK JimVulkan r10")
                && legacy.rating(jim).isEmpty(), "a development record's last_good is read as a presented frame, not as a good picture");
        DriverHealth.rate(root, jim, DriverHealth.BAD);
        DriverHealth.rate(root, faux, DriverHealth.GOOD);
        DriverHealth.rate(root, "system", DriverHealth.BAD);
        String text = new String(Files.readAllBytes(new File(root, DriverHealth.HEALTH).toPath()), StandardCharsets.UTF_8);
        check(text.contains("last_presented\t" + jim + "\n") && !text.contains("last_good"),
                "the record names the presented frame for what it is");
        DriverHealth.Record record = DriverHealth.record(root);
        check(record.rating(jim).equals("bad") && record.rating(faux).equals("good") && record.rating("system").equals("bad"),
                "the player's ratings persist, the system driver included");
        attempt(root, jim, "device", GAME_PID);
        DriverHealth.succeeded(root, GAME_PID, "1.4.363", "PanVK-G57 MC2");
        check(DriverHealth.record(root).rating(jim).equals("bad"), "a later first frame does not overwrite a problem rating");
        DriverHealth.rate(root, jim, "clear");
        check(DriverHealth.record(root).rating(jim).isEmpty(), "a rating can be removed");
        DriverHealth.forget(root, faux);
        check(DriverHealth.record(root).rating(faux).isEmpty(), "a removed driver leaves no rating");
        boolean refused = false;
        try {
            DriverHealth.rate(root, jim, "perfect");
        } catch (IOException e) {
            refused = true;
        }
        check(refused, "an unknown rating is refused");
        refused = false;
        try {
            DriverHealth.rate(root, "system\tbad", DriverHealth.GOOD);
        } catch (IOException e) {
            refused = true;
        }
        check(refused, "a key that would break the record is refused");
    }

    private static DriverRecommendation.Device phone(String manufacturer, String model, String soc, int api, String vendor,
                                                     String device) {
        return new DriverRecommendation.Device(manufacturer, model, soc, api, new String[] {vendor, device, ""});
    }

    private static void recommendations() {
        DriverRecommendation.Rule rule = DriverRecommendation.find(phone("realme", "RMX3630", "MT6789", 34, "0x13b5", "0x90930010"));
        check(rule != null && rule.pinId.equals("panvk-faux123"), "Realme 10 with Android 14 prefers PanVK Faux123");
        check(DriverRecommendation.find(phone("Realme", "rmx3630", "mt6789", 34, "", "")) != null,
                "before the first start the model and SoC suffice, in any case");
        check(DriverRecommendation.find(phone("realme", "RMX3630", "MT6789", 34, "0x13b5", "0x92020010")) == null,
                "a GPU reported with other ids is not recommended for");
        check(DriverRecommendation.find(phone("realme", "RMX3630", "MT6789", 33, "", "")) == null
                && DriverRecommendation.find(phone("realme", "RMX3630", "MT6789", 35, "", "")) == null,
                "only the tested Android version");
        check(DriverRecommendation.find(phone("Xiaomi", "22111317G", "MT6789", 34, "0x13b5", "0x90930010")) == null,
                "another phone with the same SoC and Mali-G57 keeps the default Automatic");
        check(DriverRecommendation.find(phone("samsung", "SM-A346B", "s5e8835", 34, "0x13b5", "0x90930010")) == null,
                "other Mali-G57 phones keep the default Automatic");
        check(DriverRecommendation.find(phone("motorola", "XT2203-1", "SM7325", 34, "0x5143", "0x06030500")) == null,
                "Adreno phones keep the default Automatic");
        check(DriverRecommendation.find(new DriverRecommendation.Device(null, null, null, 0, null)) == null,
                "missing facts recommend nothing");
    }

    private static final String STABLE_PIN = "id turnip-stable-v2\nrole extra\nname Stable Turnip v2\nversion 26.2.3\nfamily turnip\n"
            + "experimental yes\nauthor whitebelyash\npackage stable-turnip-V2.zip\nsha256 ee\nlibrary libvulkan_freedreno.so\n"
            + "library-sha256 ff\nmin-api 34\ngenerations 6 7 8\nmemory-modes sysmem gmem\nsysmem-gpus 710 720 722 830\n"
            + "experimental-gpus 710 720 722 812\nsuggest-gpus 830\nauto-gpus 830\n";

    private static DriverRecommendation.Device adreno(int api, int model, String[] gpu) {
        return new DriverRecommendation.Device("samsung", "SM-F966N", "SM8750", api, gpu, model);
    }

    /** Issue #84: Automatic offers Stable Turnip v2 on Adreno 830 only, on Android 14 or newer, from the descriptor. */
    private static void adrenoAutoSelection(File root) throws Exception {
        DriverPackage.Pin stable = DriverPackage.Pin.parse(STABLE_PIN);
        List<DriverPackage.Pin> pins = Collections.singletonList(stable);
        String[] none = {"", "", ""};
        check(stable.autoGpus.equals("830") && stable.suggestGpus.equals("830"), "the descriptor's auto-gpus is read");
        for (int api : new int[] {34, 35, 36, 37}) {
            DriverRecommendation.Rule rule = DriverRecommendation.find(adreno(api, 830, none), pins);
            check(rule != null && rule.pinId.equals("turnip-stable-v2") && rule.evidence.contains("Adreno 830")
                    && rule.evidence.contains("Stable Turnip v2 26.2.3"), "Adreno 830 on API " + api + " is offered Stable Turnip v2");
        }
        check(DriverRecommendation.find(adreno(33, 830, none), pins) == null
                && DriverRecommendation.find(adreno(30, 830, none), pins) == null
                && DriverRecommendation.find(adreno(0, 830, none), pins) == null,
                "below Android 14 nothing is offered");
        for (int model : new int[] {0, 83, 710, 720, 722, 810, 812, 825, 829, 840, 8300, 1830}) {
            check(DriverRecommendation.find(adreno(35, model, none), pins) == null, "Adreno " + model + " is not offered the driver");
        }
        check(DriverRecommendation.find(adreno(35, 830, none), Collections.emptyList()) == null,
                "a build that bundles no such driver offers nothing");
        check(DriverRecommendation.find(new DriverRecommendation.Device("samsung", "SM-F966N", "SM8750", 35,
                new String[] {"0x5143", "0x44050001", "Adreno (TM) 830"}), pins) == null,
                "a device the native side did not identify as Adreno 830 offers nothing, whatever the Vulkan name says");
        DriverPackage.Pin bundledRole = DriverPackage.Pin.parse(STABLE_PIN.replace("role extra", "role bundled"));
        DriverPackage.Pin panvk = DriverPackage.Pin.parse("id panvk-x\nrole extra\nname PanVK X\nversion 1\nfamily panvk\nmodels G57\n"
                + "package p.zip\nsha256 ee\nlibrary libvulkan_panfrost.so\nlibrary-sha256 ff\nmin-api 29\nauto-gpus 830\n");
        check(DriverRecommendation.find(adreno(35, 830, none), Arrays.asList(bundledRole, panvk)) == null,
                "only a Turnip driver chosen by hand can be offered by its GPU list");
        DriverPackage.Pin plain = DriverPackage.Pin.parse(STABLE_PIN.replace("auto-gpus 830\n", ""));
        check(plain.autoGpus.isEmpty() && DriverRecommendation.find(adreno(35, 830, none), Collections.singletonList(plain)) == null,
                "suggesting a GPU is not offering it");
        DriverRecommendation.Rule exact = DriverRecommendation.find(
                new DriverRecommendation.Device("realme", "RMX3630", "MT6789", 34, new String[] {"", ""}, 0), pins);
        check(exact == DriverRecommendation.RULES[0], "a device rule keeps its own recommendation");

        // Recovery: a driver that failed before its first frame is blocked and not offered again by itself.
        String key = "extra:turnip-stable-v2";
        File health = new File(root, "health");
        if (!health.mkdirs()) throw new IOException("cannot create " + health);
        write(new File(health, DriverHealth.HEALTH), "last_presented\tsystem\nlast_presented_name\tSystem driver\n");
        check(DriverHealth.blocked(health).isEmpty() && DriverHealth.record(health).lastPresented.equals("system"),
                "a 2.1.0 record whose last frame came from the system driver blocks nothing");
        write(new File(health, DriverHealth.ATTEMPT), "key=" + key + "\nsource=extra\nfamily=turnip\nname=Stable Turnip v2 26.2.3\n"
                + "library=libvulkan_freedreno.so\nstage=loading\nreason=\npid=" + GAME_PID + "\nstarted=1\n");
        check(DriverHealth.settle(health, null, pid -> true, 10) == null && DriverHealth.blocked(health).isEmpty(),
                "a start still running is not a failure");
        String failure = DriverHealth.settle(health, new DriverHealth.Ending(GAME_PID, true, "SIGSEGV"), pid -> false, 11);
        check(failure != null && DriverHealth.blocked(health).equals(key + "\n"),
                "a crash while the driver loaded blocks Stable Turnip v2");
        check(DriverHealth.record(health).lastPresented.equals("system"), "the earlier frame stays a history, not a recovery");
        check(DriverHealth.settle(health, null, pid -> false, 12) == null && DriverHealth.record(health).failures.size() == 1,
                "nothing retries or records it again by itself");
        write(new File(health, DriverHealth.ATTEMPT), "key=" + key + "\nsource=extra\nfamily=turnip\nname=Stable Turnip v2 26.2.3\n"
                + "library=libvulkan_freedreno.so\nstage=device\nreason=\npid=" + GAME_PID + "\nstarted=2\n");
        check(DriverHealth.settle(health, new DriverHealth.Ending(GAME_PID, true, "SIGSEGV\n#00 pc 0x10 libvulkan_freedreno.so"),
                pid -> false, 13) != null && DriverHealth.record(health).failures.size() == 1,
                "a crash inside the driver library after the device exists blames it, once");
        DriverHealth.retry(health, key);
        check(DriverHealth.blocked(health).isEmpty(), "the player's Retry is the only way back");
        write(new File(health, DriverHealth.ATTEMPT), "key=" + key + "\nsource=extra\nfamily=turnip\nname=Stable Turnip v2 26.2.3\n"
                + "library=libvulkan_freedreno.so\nstage=device\nreason=\npid=" + GAME_PID + "\nstarted=3\n");
        check(DriverHealth.succeeded(health, GAME_PID, "1.4", "Adreno (TM) 830")
                && DriverHealth.record(health).lastPresented.equals(key) && DriverHealth.blocked(health).isEmpty(),
                "after a retry the first frame makes it the last driver that presented");
        DriverHealth.rate(health, key, DriverHealth.BAD);
        check(DriverHealth.BAD.equals(DriverHealth.record(health).rating(key)),
                "a picture the player rates bad is kept apart from the failure record, and VulkanDriverStore stops offering it");
    }

    private static void memoryModes(File root) throws Exception {
        List<String> none = Collections.emptyList();
        new DriverSelection("extra", "turnip-stable-v2", "sysmem").write(root);
        DriverSelection forced = DriverSelection.read(root, none);
        check(forced.memory.equals("sysmem") && forced.format().equals("extra\nturnip-stable-v2\nv2\nmemory=sysmem\n"),
                "memory mode: a forced mode persists with the driver it was chosen for");
        new DriverSelection("extra", "panvk-kbase").write(root);
        check(DriverSelection.read(root, none).memory.isEmpty(), "memory mode: another driver starts at Automatic");
        check(DriverSelection.parse("turnip\n\nv2\nmemory=gmem\n", none).memory.equals("gmem")
                && DriverSelection.parse("auto\n\nv2\nmemory=gmem\n", none).memory.isEmpty()
                && DriverSelection.parse("system\n\nv2\nmemory=sysmem\n", none).memory.isEmpty()
                && DriverSelection.parse("turnip\n\nv2\nmemory=all\n", none).memory.isEmpty(),
                "memory mode: only a chosen bundled driver keeps sysmem or gmem");

        DriverPackage.Pin stable = DriverPackage.Pin.parse("id turnip-stable-v2\nrole extra\nname Stable Turnip v2\n"
                + "version 26.2.3\nfamily turnip\nexperimental yes\nauthor whitebelyash\npackage s.zip\nsha256 ee\n"
                + "library libvulkan_freedreno.so\nlibrary-sha256 ff\nmin-api 34\ngenerations 6 7 8\n"
                + "memory-modes sysmem gmem\nsysmem-gpus 710 720 722 830\nexperimental-gpus 710 720 722 812\n"
                + "suggest-gpus 830\n");
        check(stable.deviceError(33, 4096) != null && stable.deviceError(34, 4096) == null
                && stable.deviceError(36, 16384) == null, "memory mode: the pin's real minimum API and page sizes gate the driver");
        String text = DriverCatalog.format(new DriverSelection("extra", "turnip-stable-v2", "sysmem"), "x", new String[] {"", "", ""},
                Collections.singletonList(new DriverCatalog.Bundled("extra", stable, null, "")), Collections.emptyList(),
                new HashMap<>(), new DriverHealth.Record(), null);
        check(text.startsWith("selected\textra\tturnip-stable-v2\nmemory\tsysmem\n") && text.contains(
                "\ntraits\tturnip-stable-v2\tsysmem gmem\t710 720 722 830\t710 720 722 812\t830\twhitebelyash\n"),
                "memory mode: the catalog names the mode and the driver's GPU traits");
    }

    private static void catalog(File root) throws Exception {
        if (!root.mkdirs()) throw new IOException("cannot create " + root);
        byte[] library = AndroidDiagnosticsTests.driverElf(183);
        File packages = new File(root, "packages");
        String meta = "{\"name\": \"PanVK\\tTabbed\", \"vendor\": \"Mesa\", \"driverVersion\": \"26.0\", \"minApi\": 31, "
                + "\"libraryName\": \"libvulkan_panfrost.so\", \"description\": \"two\\nlines\"}";
        java.io.ByteArrayOutputStream zip = new java.io.ByteArrayOutputStream();
        try (java.util.zip.ZipOutputStream out = new java.util.zip.ZipOutputStream(zip)) {
            out.putNextEntry(new java.util.zip.ZipEntry("meta.json"));
            out.write(meta.getBytes(StandardCharsets.UTF_8));
            out.putNextEntry(new java.util.zip.ZipEntry("libvulkan_panfrost.so"));
            out.write(library);
        }
        DriverPackage.Installed panvk = DriverPackage.install(new java.io.ByteArrayInputStream(zip.toByteArray()), packages,
                new DriverPackage.Device(33, 4096, true, false, true, name -> false));
        DriverPackage.Pin pin = DriverPackage.Pin.parse("version 26.3.1\npackage T.zip\nsha256 aa\nlibrary vulkan.turnip.so\n"
                + "library-sha256 bb\nmin-api 34\ngenerations 6 7\n");
        List<DriverCatalog.Bundled> bundled = new ArrayList<>();
        bundled.add(new DriverCatalog.Bundled("bundled", pin, null, ""));
        bundled.add(new DriverCatalog.Bundled("legacy", null, null, ""));
        DriverPackage.Pin kbase = DriverPackage.Pin.parse("id panvk-kbase\nrole extra\nname PanVK Kbase\nversion 26.3.1\n"
                + "family panvk\nexperimental yes\ngpus Mali v6-v14\npackage K.zip\nsha256 cc\nlibrary libvulkan_panfrost.so\n"
                + "library-sha256 dd\nmin-api 29\nmodels G72 G52 G57 G78 G710 G615 G715 G720 G925 G1-Ultra\n");
        bundled.add(new DriverCatalog.Bundled("extra", kbase, null, ""));
        Map<String, String> integrity = new HashMap<>();
        integrity.put(panvk.id(), "driver package PanVK: changed after installation");
        DriverHealth.Record health = new DriverHealth.Record();
        health.failures.add(new DriverHealth.Failure("custom:" + panvk.id(), 1, "PanVK\tfailed"));
        String text = DriverCatalog.format(new DriverSelection("custom", panvk.id()), "Mediatek MT6789",
                new String[] {"0x13b5", "0x00009093", "Mali-G57 MC2"}, bundled, Collections.singletonList(panvk), integrity, health,
                null);
        String[] lines = text.split("\n");
        check(lines[0].equals("selected\tcustom\t" + panvk.id()) && lines[1].equals("soc\tMediatek MT6789"),
                "catalog: the choice and the SoC come first");
        check(lines[2].equals("gpu\t0x13b5\t0x00009093\tMali-G57 MC2"), "catalog: the GPU of the last start follows the SoC");
        check(lines[3].equals("bundled\t0\t\tMesa Turnip 26.3.1\t26.3.1\t34\t67\taa\t\tturnip\tturnip\t0\t\t\t16384"),
                "catalog: a bundled driver this device did not install is listed with its minimum and page size");
        check(!text.contains("legacy\t"), "catalog: a build without Turnip Legacy lists none");
        check(lines[4].equals("extra\t0\t\tPanVK Kbase 26.3.1\t26.3.1\t29\t\tcc\t\tpanvk-kbase\tpanvk\t1\tMali v6-v14"
                + "\tG72 G52 G57 G78 G710 G615 G715 G720 G925 G1-Ultra\t16384"),
                "catalog: a bundled driver chosen by hand with its stable id, family, experimental mark, GPUs and models");
        String[] fields = lines[5].split("\t", -1);
        check(fields.length == 12 && fields[0].equals("package") && fields[2].equals("PanVK Tabbed") && fields[5].equals("panvk")
                && fields[6].equals("31") && fields[7].equals(panvk.packageSha()) && fields[9].equals("two lines")
                && fields[10].startsWith("driver package PanVK"),
                "catalog: an import with its family, minimum, hash and integrity, on one line");
        check(lines[6].equals("failed\tcustom:" + panvk.id() + "\tPanVK failed"), "catalog: failures without stray tabs");
        check(!DriverCatalog.format(new DriverSelection("auto", ""), "x", new String[] {"", "", ""}, bundled,
                Collections.emptyList(), integrity, new DriverHealth.Record(), null).contains("gpu\t"),
                "catalog: no GPU line before the first start");
        check(DriverCatalog.withImport(text, null).equals(text)
                && DriverCatalog.withImport(text, panvk.id()).equals(text + "imported\t" + panvk.id() + "\n"),
                "catalog: the answer to an import names the new package");
    }

    private static void bundledStates(File root) throws Exception {
        byte[] library = AndroidDiagnosticsTests.driverElf(183);
        byte[] archive = AndroidDiagnosticsTests.zip("meta.json",
                "{\"name\": \"PanVK\", \"minApi\": 29, \"libraryName\": \"libvulkan_panfrost.so\"}",
                "libvulkan_panfrost.so", library);
        DriverPackage.Pin pin = AndroidDiagnosticsTests.extraPin("panvk-faux123", "panvk", "", archive, library, 29, 4096);
        DriverPackage.Device mali = new DriverPackage.Device(33, 4096, true, false, true, name -> false);
        List<String> carried = Arrays.asList("driver.txt", pin.packageName);
        List<String> absent = Collections.singletonList("driver.txt");
        int[] opened = {0};
        DriverPackage.Source asset = () -> {
            opened[0]++;
            return new java.io.ByteArrayInputStream(archive);
        };
        File dir = new File(root, pin.id);

        DriverCatalog.Bundled entry = DriverCatalog.bundled(pin, mali, dir, carried, asset, false);
        check(entry.installed == null && entry.error.isEmpty() && opened[0] == 0 && !dir.exists(),
                "bundled state: a driver not yet extracted is offered and nothing is written");
        entry = DriverCatalog.bundled(pin, mali, dir, carried, asset, true);
        check(entry.installed != null && entry.error.isEmpty() && opened[0] == 1, "bundled state: extracted when a start needs it");
        String id = entry.installed == null ? "" : entry.installed.id();

        DriverCatalog.Bundled kept = DriverCatalog.bundled(pin, mali, dir, carried, asset, false);
        check(kept.installed != null && kept.installed.id().equals(id) && opened[0] == 1,
                "bundled state: an extracted driver keeps its id when this start does not need it");
        DriverHealth.Record health = new DriverHealth.Record();
        health.failures.add(new DriverHealth.Failure("extra:" + id, 1, "PanVK stopped"));
        String text = DriverCatalog.format(new DriverSelection("auto", ""), "x", new String[] {"", "", ""},
                Collections.singletonList(kept), Collections.emptyList(), new HashMap<>(), health, null);
        check(text.contains("\nextra\t1\t" + id + "\t") && text.contains("\nfailed\textra:" + id + "\t"),
                "bundled state: a driver blocked after a failure is listed under the id its failure names");
        health.lastPresented = "extra:" + id;
        health.ratings.put("extra:" + id, DriverHealth.GOOD);
        text = DriverCatalog.format(new DriverSelection("auto", ""), "x", new String[] {"", "", ""},
                Collections.singletonList(kept), Collections.emptyList(), new HashMap<>(), health,
                DriverRecommendation.RULES[0]);
        check(text.contains("\nlast_presented\textra:" + id + "\t") && text.contains("\nrated\textra:" + id + "\tgood\n")
                && text.contains("\nrecommended\tpanvk-faux123\t") && !text.contains("last_good"),
                "catalog: the presented frame, the player's rating and the device recommendation");

        for (boolean needed : new boolean[] {false, true}) {
            entry = DriverCatalog.bundled(pin, mali, dir, absent, asset, needed);
            check(entry.installed == null && entry.error.contains("does not carry") && opened[0] == 1,
                    "bundled state: a driver missing from the APK is not offered, even with an earlier copy");
        }

        if (kept.installed != null) Files.write(new File(kept.installed.dir, kept.installed.library).toPath(), new byte[] {1});
        entry = DriverCatalog.bundled(pin, mali, dir, carried, asset, false);
        check(entry.installed == null && entry.error.isEmpty(),
                "bundled state: a damaged copy is not reported as extracted");
        entry = DriverCatalog.bundled(pin, mali, dir, carried, asset, true);
        check(entry.installed != null && DriverPackage.integrityError(entry.installed) == null && opened[0] == 2,
                "bundled state: a damaged copy is extracted again before it is used");

        File cut = new File(root, "interrupted");
        File staging = new File(cut, ".import-1");
        if (!staging.mkdirs()) throw new IOException("cannot create " + staging);
        write(new File(staging, "libvulkan_panfrost.so"), "partial");
        write(new File(cut, ".download-1"), "partial");
        entry = DriverCatalog.bundled(pin, mali, cut, carried, asset, false);
        check(entry.installed == null && entry.error.isEmpty(), "bundled state: an interrupted extraction is not an installation");
        entry = DriverCatalog.bundled(pin, mali, cut, carried, asset, true);
        check(entry.installed != null && entry.error.isEmpty() && !staging.exists(),
                "bundled state: an interrupted extraction is redone");

        File bad = new File(root, "corrupted");
        DriverPackage.Source damaged = () -> new java.io.ByteArrayInputStream(Arrays.copyOf(archive, archive.length - 1));
        entry = DriverCatalog.bundled(pin, mali, bad, carried, damaged, true);
        check(entry.installed == null && entry.error.contains("SHA-256") && DriverPackage.installedPin(bad, pin) == null,
                "bundled state: a corrupted package is refused and installs nothing");

        File never = new File(root, "incompatible");
        entry = DriverCatalog.bundled(pin, new DriverPackage.Device(33, 4096, true, true, false, name -> false), never,
                carried, asset, true);
        check(entry.installed == null && entry.error.contains("Mali"), "bundled state: another GPU family is not offered");
        entry = DriverCatalog.bundled(pin, new DriverPackage.Device(33, 16384, true, false, true, name -> false), never,
                carried, asset, true);
        check(entry.installed == null && entry.error.contains("4 KiB"), "bundled state: a page size it cannot load on");
        entry = DriverCatalog.bundled(pin, new DriverPackage.Device(28, 4096, true, false, true, name -> false), never,
                carried, asset, true);
        check(entry.installed == null && entry.error.isEmpty() && !never.exists(),
                "bundled state: an older Android is left to the native policy, nothing extracted");
    }

    private static DriverPackage.Pin turnipPin(String id, String role, int minApi, byte[] archive, byte[] library)
            throws Exception {
        return DriverPackage.Pin.parse("id " + id + "\nrole " + role + "\nname " + id + "\nversion 26.3.1\nfamily turnip\n"
                + "package " + id + ".zip\nsha256 " + AndroidDiagnosticsTests.hex(archive) + "\nlibrary vulkan.turnip.so\n"
                + "library-sha256 " + AndroidDiagnosticsTests.hex(library) + "\nmin-api " + minApi
                + "\npage-size 16384\ngenerations 6 7\n");
    }

    // DCP-CGJH5E: Retroid Pocket 6 (Adreno 740 over KGSL, Android 13, 4 KiB pages). Mesa Turnip (API 34) is left to the
    // native policy's wording and never extracted; Turnip Legacy (API 29), which Automatic then needs, is extracted.
    private static void retroidPocket6(File root) throws Exception {
        byte[] library = AndroidDiagnosticsTests.driverElf(183);
        byte[] archive = AndroidDiagnosticsTests.zip("meta.json",
                "{\"name\": \"Turnip\", \"minApi\": 29, \"libraryName\": \"vulkan.turnip.so\"}", "vulkan.turnip.so", library);
        DriverPackage.Device rp6 = new DriverPackage.Device(33, 4096, true, true, false, name -> false);
        DriverPackage.Pin turnip = turnipPin("turnip", "bundled", 34, archive, library);
        DriverPackage.Pin legacy = turnipPin("turnip-legacy", "legacy", 29, archive, library);
        DriverPackage.Source asset = () -> new java.io.ByteArrayInputStream(archive);
        File turnipDir = new File(root, "turnip");
        DriverCatalog.Bundled skipped = DriverCatalog.bundled(turnip, rp6, turnipDir,
                Arrays.asList("driver.txt", turnip.packageName), asset, true);
        check(skipped.installed == null && skipped.error.isEmpty() && !turnipDir.exists(),
                "rp6: Mesa Turnip below its minimum API is not extracted");
        DriverCatalog.Bundled chosen = DriverCatalog.bundled(legacy, rp6, new File(root, "legacy"),
                Arrays.asList("driver.txt", legacy.packageName), asset, true);
        check(chosen.installed != null && chosen.error.isEmpty() && DriverPackage.integrityError(chosen.installed) == null,
                "rp6: Turnip Legacy is extracted intact for Automatic");
        DriverCatalog.Bundled missing = DriverCatalog.bundled(legacy, rp6, new File(root, "missing"),
                Collections.singletonList("driver.txt"), asset, true);
        check(missing.installed == null && missing.error.contains("does not carry"),
                "rp6: a build without Turnip Legacy says so, and the native policy keeps the system driver");
    }

    private static void reportFields() {
        Map<String, String> record = new HashMap<>();
        record.put("turnip", "0");
        check("system".equals(DeviceReport.driverKind(record)), "report: a 2.0.0 record without a family");
        record.put("turnip", "1");
        check("turnip".equals(DeviceReport.driverKind(record)), "report: a 2.0.0 Turnip record");
        record.put("driver_family", "panvk");
        check(DeviceReport.driverKind(record) == null, "report: PanVK is left out, the lobby knows only turnip and system");
        record.put("driver_family", "system");
        check("system".equals(DeviceReport.driverKind(record)), "report: the system driver");
        check("turnip".equals(DeviceReport.configuredKind("turnip-legacy")) && "auto".equals(DeviceReport.configuredKind("auto"))
                && DeviceReport.configuredKind("custom") == null && DeviceReport.configuredKind(null) == null,
                "report: the configured driver in the lobby's terms");
    }
}
