// SPDX-License-Identifier: GPL-2.0-or-later
// Headless tests of Share Device Diagnostics' pure Java parts (SessionStats, DeviceReport). Run by AndroidDiagnosticsTests.
package io.github.dragonscrownpropc;

import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.Arrays;
import java.util.LinkedHashMap;
import java.util.Map;

final class DeviceDiagnosticsTests {
    private DeviceDiagnosticsTests() {}

    private static void check(boolean ok, String what) {
        AndroidDiagnosticsTests.check(ok, "device diagnostics: " + what);
    }

    static void run(File dir) throws IOException {
        if (!dir.mkdirs()) throw new IOException("cannot create " + dir);
        foregroundAccounting();
        summaryRoundTrip();
        damagedSummary();
        buildLabel();
        summaryFiles(new File(dir, "runs"));
        outcomes();
        frameTiming();
        gpuRecord(new File(dir, "gpu"));
        graphicsFields();
        deviceFields();
        sessionFields();
        jsonShape();
        queue(new File(dir, "files"));
        fexVersion();
    }

    private static void foregroundAccounting() {
        SessionStats stats = new SessionStats();
        stats.update(1_000, 0, true);
        stats.update(11_000, 0, true);
        check(stats.durationMs == 10_000 && stats.foregroundMs == 0 && stats.frames == 0,
                "time before the first frame counts toward the run, not the frame rate");
        stats.update(21_000, 600, true);
        check(stats.foregroundMs == 0, "the span in which the first frames arrived is not a measured span");
        stats.update(31_000, 1_200, false);
        check(stats.foregroundMs == 10_000 && stats.frames == 600, "a foreground span with frames counts");
        stats.update(91_000, 1_250, true);
        check(stats.durationMs == 90_000 && stats.foregroundMs == 10_000 && stats.frames == 600,
                "background time is never on screen");
        stats.update(91_000, 1_250, true);
        stats.update(90_000, 1_260, true);
        check(stats.durationMs == 90_000, "a clock that does not advance adds nothing");
        stats.rss(-1);
        stats.rss(900);
        stats.rss(1_100);
        check(stats.rssPeakMiB == 1_100 && stats.rssAverageMiB() == 1_000, "RSS peak and average, unreadable skipped");
    }

    private static long[] histogram() {
        long[] hist = new long[SessionStats.FRAME_BUCKETS];
        for (int i = 0; i < hist.length; i++) hist[i] = i * 10L;
        return hist;
    }

    private static void summaryRoundTrip() {
        SessionStats stats = new SessionStats();
        stats.durationMs = 120_500;
        stats.foregroundMs = 100_000;
        stats.frames = 5_994;
        stats.rss(1_500);
        stats.memoryPressure = 2;
        stats.freezes = 1;
        long[] snapshot = new long[4 + SessionStats.FRAME_BUCKETS];
        snapshot[0] = 1920;
        snapshot[1] = 1080;
        snapshot[2] = 1;
        snapshot[3] = 1_048_576;
        System.arraycopy(histogram(), 0, snapshot, 4, SessionStats.FRAME_BUCKETS);
        stats.snapshot(snapshot);
        stats.build("CUSA10454", "CUSA10454 1.00 USA (USA)");
        stats.driverConfigured = "turnip";
        SessionStats back = SessionStats.parse(stats.format());
        check(back.durationMs == 120_500 && back.foregroundMs == 100_000 && back.frames == 5_994, "times and frames survive");
        check(back.renderWidth == 1920 && back.renderHeight == 1080 && back.online, "render size and Online Play survive");
        check(back.pssPeakMiB == 1_024 && back.pssAverageMiB() == 1_024, "PSS from KiB to MiB");
        check(back.rssPeakMiB == 1_500 && back.memoryPressure == 2 && back.freezes == 1, "memory and events survive");
        check(Arrays.equals(back.frameMs, histogram()), "the frame-time histogram survives");
        check("CUSA10454".equals(back.title) && "1.00".equals(back.update) && "turnip".equals(back.driverConfigured),
                "the build and the driver selection survive");
        SessionStats offline = new SessionStats();
        offline.snapshot(new long[] {0, 0, 0, 0});
        check(!offline.online && offline.renderWidth == 0 && offline.frameMs.length == 0,
                "a snapshot before the video core runs leaves the size and histogram unknown");
        offline.snapshot(null);
        offline.snapshot(new long[] {1, 2});
        check(offline.renderWidth == 0, "a short or missing snapshot is ignored");
    }

    private static void damagedSummary() {
        SessionStats stats = SessionStats.parse("frames=abc\nduration_ms=-5\nframe_ms=1,2,3\nrender=x\ntitle=CUSA 1\n"
                + "driver_configured=é\nmemory_pressure=7\nnot a line\n");
        check(stats.frames == 0 && stats.durationMs == 0, "unreadable or negative values stay 0");
        check(stats.frameMs.length == 0, "a histogram of the wrong length is dropped");
        check(stats.title.isEmpty() && stats.driverConfigured.isEmpty(), "text with spaces or non-ASCII is dropped");
        check(stats.memoryPressure == 7, "readable values beside damaged ones are kept");
    }

    private static void buildLabel() {
        SessionStats stats = new SessionStats();
        stats.build("CUSA07001", "CUSA07001 1.03 JPN (JPN)");
        check("CUSA07001".equals(stats.title) && "1.03".equals(stats.update), "title and update from the build label");
        stats.build("", "something else");
        check(stats.title.isEmpty() && stats.update.isEmpty(), "no build: nothing guessed");
        stats.build("CUSA10454", null);
        check("CUSA10454".equals(stats.title) && stats.update.isEmpty(), "no label: no update");
    }

    private static void summaryFiles(File filesDir) throws IOException {
        File file = SessionStats.fileFor(filesDir, "dcp-0007.log");
        check(file.getName().equals("dcp-0007.stats") && file.getParentFile().getName().equals("runs"),
                "the summary is named after its session log");
        check(SessionStats.read(file) == null, "no summary reads as null");
        SessionStats stats = new SessionStats();
        stats.frames = 42;
        SessionStats.write(file, stats);
        check(SessionStats.read(file).frames == 42 && !new File(file.getPath() + ".tmp").exists(),
                "written whole through a temporary file");
        File dir = file.getParentFile();
        File other = new File(dir, "keep.txt");
        Files.write(other.toPath(), "x".getBytes(StandardCharsets.UTF_8));
        long now = System.currentTimeMillis();
        for (int i = 0; i < SessionStats.KEEP + 3; i++) {
            File run = new File(dir, "dcp-1" + i + ".stats");
            SessionStats.write(run, stats);
            check(run.setLastModified(now - (SessionStats.KEEP + 3 - i) * 1000L), "set the age of a summary");
        }
        check(file.setLastModified(now), "make the first summary the newest");
        SessionStats.trim(dir);
        String[] left = dir.list((d, name) -> name.endsWith(SessionStats.SUFFIX));
        check(left != null && left.length == SessionStats.KEEP, "only the newest summaries are kept");
        check(file.isFile() && other.isFile(), "the newest and files of other kinds are never removed");
        File big = new File(dir, "big.stats");
        Files.write(big.toPath(), new byte[8192]);
        check(SessionStats.read(big) == null, "an oversized summary is not read");
    }

    private static SessionOutcome.Exit exit(int reason, int status) {
        SessionOutcome.Exit exit = new SessionOutcome.Exit();
        exit.reason = reason;
        exit.status = status;
        return exit;
    }

    private static void frameTiming() {
        SessionStats stats = new SessionStats();
        stats.update(1_000, 0, true);
        check(!stats.awaitsFirstFrame(0), "no frame yet");
        check(stats.awaitsFirstFrame(5), "the first frame starts the measurement");
        stats.update(3_000, 5, true);
        check(!stats.awaitsFirstFrame(40), "anchored once");
        stats.update(13_000, 305, true);
        check(stats.foregroundMs == 10_000 && stats.frames == 300, "time on screen counts from the first frame");
        stats.end();
        stats.update(73_000, 305, true);
        stats.update(133_000, 305, true);
        check(stats.foregroundMs == 10_000 && stats.frames == 300, "the report screen is not play time");
        check(stats.durationMs == 132_000, "the run's length still counts");
    }

    private static void outcomes() {
        check(DeviceReport.outcome(exit(SessionOutcome.REASON_USER_STOPPED, 0), false, null, 0).equals("user_closed"),
                "stopped by the user");
        check(DeviceReport.outcome(exit(SessionOutcome.REASON_USER_REQUESTED, 0), false, null, 2).equals("user_closed"),
                "closing a stalled game is still the user's choice");
        check(DeviceReport.outcome(null, false, "STOP: Vulkan driver: vkCreateInstance failed\n", 0).equals("graphics_failed"),
                "a Vulkan driver stop is a graphics failure");
        check(DeviceReport.outcome(exit(SessionOutcome.REASON_SIGNALED, 9), false,
                "STOP: video core initialization failed:\nno device", 0).equals("graphics_failed"),
                "a video core stop is a graphics failure");
        check(DeviceReport.outcome(exit(SessionOutcome.REASON_CRASH_NATIVE, 11), false, null, 0).equals("native_crash"),
                "native crash");
        check(DeviceReport.outcome(exit(SessionOutcome.REASON_CRASH, 0), false, null, 0).equals("java_crash"), "Java crash");
        check(DeviceReport.outcome(exit(SessionOutcome.REASON_ANR, 0), false, null, 3).equals("anr"), "ANR before freeze");
        check(DeviceReport.outcome(exit(SessionOutcome.REASON_LOW_MEMORY, 0), false, null, 0).equals("low_memory"),
                "low memory");
        check(DeviceReport.outcome(exit(SessionOutcome.REASON_EXCESSIVE_RESOURCE_USAGE, 0), false, null, 0)
                .equals("low_memory"), "excessive resource use");
        check(DeviceReport.outcome(exit(SessionOutcome.REASON_USER_REQUESTED, 0), false, null, 0).equals("user_closed"),
                "closed from recent apps");
        check(DeviceReport.outcome(exit(SessionOutcome.REASON_SIGNALED, 9), true, "exit", 0).equals("normal"),
                "Exit Game, then the process ended");
        check(DeviceReport.outcome(null, true, "exit", 0).equals("normal"), "Exit Game without an exit record yet");
        check(DeviceReport.outcome(exit(SessionOutcome.REASON_SIGNALED, 9), false, null, 2).equals("freeze"),
                "a run that stalled and was ended");
        check(DeviceReport.outcome(null, false, null, 0).equals("unknown"), "no record and no clean exit: unknown");
        check(DeviceReport.outcome(exit(SessionOutcome.REASON_SIGNALED, 9), false, null, 0).equals("killed"),
                "ended without a reason: an unexpected termination");
    }

    private static void gpuRecord(File dir) throws IOException {
        if (!dir.mkdirs()) throw new IOException("cannot create " + dir);
        File record = new File(dir, DeviceReport.GPU_RECORD);
        check(DeviceReport.gpuRecord(record, 1).isEmpty(), "no record: nothing known");
        Files.write(record.toPath(), ("device=Turnip Adreno (TM) 642L\ndriver=Mesa 26.3.1\nversion=26.3.1\napi=1.3.335\n"
                + "turnip=1\nprofile=modern\nrequested=auto\n").getBytes(StandardCharsets.UTF_8));
        long written = record.lastModified();
        Map<String, String> fresh = DeviceReport.gpuRecord(record, written - 1000);
        check("Turnip Adreno (TM) 642L".equals(fresh.get("device")) && "1".equals(fresh.get("turnip")),
                "a record written during the run is this run's");
        check(DeviceReport.gpuRecord(record, written + 60_000).isEmpty(),
                "a record older than the run is the previous run's and is not used");
        check(DeviceReport.gpuRecord(record, 0).isEmpty(), "an unknown start uses no record");
    }

    private static void graphicsFields() {
        Map<String, String> record = new LinkedHashMap<>();
        record.put("device", "Mali-G57 MC2");
        record.put("driver", "ARM proprietary driver v1.r38p1");
        record.put("version", "38.1.0");
        record.put("api", "1.1.177");
        record.put("turnip", "0");
        record.put("profile", "legacy");
        SessionStats stats = new SessionStats();
        stats.driverConfigured = "auto";
        stats.renderWidth = 1280;
        stats.renderHeight = 720;
        Map<String, Object> graphics = DeviceReport.graphics(record, stats);
        check("system".equals(graphics.get("driver")) && "auto".equals(graphics.get("driver_configured")),
                "the driver used and the one configured are separate");
        check("Mali-G57 MC2".equals(graphics.get("vulkan_device")) && "38.1.0".equals(graphics.get("driver_version"))
                && "1.1.177".equals(graphics.get("vulkan_version")) && "legacy".equals(graphics.get("profile")),
                "Vulkan device, driver version, Vulkan version and profile");
        check(Integer.valueOf(1280).equals(graphics.get("render_width")) && "vulkan".equals(graphics.get("backend")),
                "render size and backend");
        Map<String, Object> none = DeviceReport.graphics(new LinkedHashMap<>(), null);
        check(none.isEmpty(), "without this run's record and summary nothing is claimed");
        stats.driverConfigured = "magic";
        check(!DeviceReport.graphics(record, stats).containsKey("driver_configured"), "an unknown selection is left out");
    }

    private static void deviceFields() {
        Map<String, Object> facts = new LinkedHashMap<>();
        facts.put("android", "15");
        facts.put("api", 35);
        facts.put("manufacturer", "réalme");
        facts.put("model", "RMX3630 with a very long marketing name that goes on and on and on and on and on");
        facts.put("cores", 512);
        facts.put("ram_mib", 7_680L);
        facts.put("refresh_hz", 90);
        Map<String, Object> device = DeviceReport.device(facts);
        check("15".equals(device.get("android")) && Long.valueOf(35).equals(device.get("api")), "version and API kept");
        check(!device.containsKey("manufacturer"), "non-ASCII text is left out, not altered");
        check(((String) device.get("model")).length() <= 64, "long text is cut to the lobby's limit");
        check(!device.containsKey("cores"), "a number past the lobby's range is left out");
        check(Long.valueOf(7_680).equals(device.get("ram_mib")) && Long.valueOf(90).equals(device.get("refresh_hz")),
                "RAM and refresh rate kept");
    }

    private static void sessionFields() {
        SessionStats stats = new SessionStats();
        stats.durationMs = 3_600_000;
        stats.foregroundMs = 3_000_000;
        stats.frames = 180_000;
        stats.frameMs = histogram();
        stats.freezes = 1;
        Map<String, Object> crash = DeviceReport.session("native_crash", exit(SessionOutcome.REASON_CRASH_NATIVE, 11), stats, 3_590);
        check(Long.valueOf(3_600).equals(crash.get("duration_s")) && Long.valueOf(3_000).equals(crash.get("foreground_s")),
                "duration and time on screen in seconds");
        check(Integer.valueOf(11).equals(crash.get("signal")), "a native crash carries its signal");
        check(crash.get("frame_ms") instanceof long[] && ((long[]) crash.get("frame_ms")).length == SessionStats.FRAME_BUCKETS,
                "the histogram, not frame samples");
        check(Boolean.FALSE.equals(crash.get("graphics_failed")), "not a graphics failure");
        Map<String, Object> killed = DeviceReport.session("killed", exit(SessionOutcome.REASON_SIGNALED, 9), stats, 4_000);
        check(!killed.containsKey("signal"), "only native crashes carry a signal");
        check(Long.valueOf(4_000).equals(killed.get("duration_s")), "the exit record's length when the summary is behind");
        Map<String, Object> bare = DeviceReport.session("graphics_failed", null, null, -1);
        check(Long.valueOf(0).equals(bare.get("duration_s")) && !bare.containsKey("frames") && !bare.containsKey("frame_ms")
                && Boolean.TRUE.equals(bare.get("graphics_failed")), "without a summary only the outcome is known");
        stats.durationMs = 30L * 24 * 3600 * 1000;
        stats.foregroundMs = stats.durationMs;
        Map<String, Object> long_run = DeviceReport.session("normal", null, stats, -1);
        check((Long) long_run.get("duration_s") <= 7L * 24 * 3600
                && (Long) long_run.get("foreground_s") <= (Long) long_run.get("duration_s"), "lengths stay in range");
    }

    private static void jsonShape() {
        Map<String, Object> device = new LinkedHashMap<>();
        device.put("model", "Quote\" and \\ slash");
        Map<String, Object> session = new LinkedHashMap<>();
        session.put("outcome", "normal");
        session.put("frame_ms", new long[] {1, 2});
        session.put("online", false);
        String json = DeviceReport.json("0123456789abcdef0123456789abcdef", 1_700_000_000_000L, device,
                new LinkedHashMap<>(), new LinkedHashMap<>(), session);
        check(json.startsWith("{\"id\":\"0123456789abcdef0123456789abcdef\",\"format\":1,\"created_ms\":1700000000000,"),
                "id, format and creation time first");
        check(json.contains("\"model\":\"Quote\\\" and \\\\ slash\""), "strings are escaped");
        check(json.contains("\"frame_ms\":[1,2]") && json.contains("\"online\":false"), "arrays and booleans");
        check(json.contains("\"graphics\":{}") && json.contains("\"game\":{}"), "empty sections stay objects");
        String lower = json.toLowerCase(java.util.Locale.ROOT);
        for (String banned : new String[] {"serial", "imei", "android_id", "account", "phone", "token", "secret"})
            check(!lower.contains(banned), "no " + banned + " field");
        String a = DeviceReport.newId();
        String b = DeviceReport.newId();
        check(a.matches("[0-9a-f]{32}") && !a.equals(b), "a fresh random id per report");
    }

    private static void queue(File filesDir) throws IOException {
        String id = DeviceReport.newId();
        File file = DeviceReport.queue(filesDir, id, "{\"id\":\"" + id + "\"}");
        check(file.getName().equals(id + ".json") && file.getParentFile().equals(new File(filesDir, DeviceReport.PENDING_DIR)),
                "queued under telemetry/pending by id");
        check(!new File(file.getParentFile(), id + ".json.tmp").exists(), "no temporary file is left");
        StringBuilder huge = new StringBuilder();
        while (huge.length() <= DeviceReport.MAX_BYTES) huge.append("0123456789");
        boolean refused = false;
        try {
            DeviceReport.queue(filesDir, DeviceReport.newId(), huge.toString());
        } catch (IOException e) {
            refused = true;
        }
        String[] files = file.getParentFile().list();
        check(refused && files != null && files.length == 1, "an oversized report is refused and nothing is written");
    }

    private static void fexVersion() {
        check("f2b679f".equals(DeviceReport.fexVersion("version: 1.7.0\nFEXCore: f2b679f\n")), "the FEX commit");
        check(DeviceReport.fexVersion("FEXCore: not used (x86-64 development package: guest code runs natively)\n") == null,
                "no FEX in an x86-64 package");
        check(DeviceReport.fexVersion("FEXCore: not built into this package\n") == null, "no FEX built in");
        check(DeviceReport.fexVersion(null) == null && DeviceReport.fexVersion("version: 1\n") == null, "no line: unknown");
    }
}
