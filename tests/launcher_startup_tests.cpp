// The launcher starts without Vulkan. Pure logic on scripted systems: no window, no SDL, no Vulkan and no game.
// The same file is compiled by tools/test-linux-launcher.sh, so the Linux renderer order is checked here too.

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "dcp_vulkan_probe.h"
#include "graphics_cards.h"
#include "launcher_renderer.h"

namespace fs = std::filesystem;
using namespace dcp;
namespace probe = DcpVulkanProbe;

namespace {

int g_checks = 0;
int g_failures = 0;

#define CHECK(condition)                                                                   \
    do {                                                                                   \
        ++g_checks;                                                                        \
        if (!(condition)) {                                                                \
            ++g_failures;                                                                  \
            std::printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #condition);             \
        }                                                                                  \
    } while (0)

bool Contains(const std::string& text, const std::string& part) {
    return text.find(part) != std::string::npos;
}

// ---- launcher renderer ----

struct ScriptedRenderers {
    std::vector<std::string> events;
    std::vector<std::string> failing;
    RendererStage stage = RendererStage::kCreate;

    std::optional<RendererFailure> Open(std::string_view name) {
        events.push_back("open:" + std::string(name));
        for (const std::string& bad : failing) {
            if (bad == name) {
                return RendererFailure{stage, "scripted failure of " + AttemptLabel(name)};
            }
        }
        return std::nullopt;
    }
    void Discard() { events.push_back("discard"); }

    RendererSelection Select(std::string_view requested, bool windows) {
        return SelectLauncherRenderer(requested, windows, [this](std::string_view name) { return Open(name); },
                                      [this] { Discard(); });
    }
};

void TestRendererValues() {
    CHECK(ParseLauncherRenderer("auto", true) && ParseLauncherRenderer("auto", false));
    CHECK(ParseLauncherRenderer("software", true) && ParseLauncherRenderer("software", false));
    CHECK(ParseLauncherRenderer("direct3d11", true));
    CHECK(!ParseLauncherRenderer("direct3d11", false));
    for (const char* invalid : {"", "Software", "AUTO", "d3d11", "vulkan", "opengl", "software ", "--launcher"}) {
        CHECK(!ParseLauncherRenderer(invalid, true));
        CHECK(!ParseLauncherRenderer(invalid, false));
    }
}

void TestRendererOrder() {
    const auto windows = LauncherRendererOrder(true);
    CHECK(windows.size() == 2 && windows[0] == "direct3d11" && windows[1] == "software");
    const auto linux_order = LauncherRendererOrder(false);
    CHECK(linux_order.size() == 2 && linux_order[0].empty() && linux_order[1] == "software");
    CHECK(LauncherRendererOrder(true, "auto") == windows && LauncherRendererOrder(false, "auto") == linux_order);

    const auto software = LauncherRendererOrder(true, "software");
    CHECK(software.size() == 1 && software[0] == "software");
    CHECK(LauncherRendererOrder(false, "software") == software);
    const auto direct3d11 = LauncherRendererOrder(true, "direct3d11");
    CHECK(direct3d11.size() == 1 && direct3d11[0] == "direct3d11");
    CHECK(LauncherRendererOrder(false, "direct3d11") == linux_order);

    // The launcher never draws through Vulkan or OpenGL, by default or by request.
    for (const bool is_windows : {true, false}) {
        for (const char* request : {"auto", "software", "direct3d11", "vulkan", "opengl", ""}) {
            for (const std::string_view name : LauncherRendererOrder(is_windows, request)) {
                CHECK(name.empty() || name == "software" || name == "direct3d11");
            }
        }
    }
    CHECK(RendererModulesToPin("direct3d11").size() == 2 && RendererModulesToPin("software").empty());
}

void TestRendererSelection() {
    {
        ScriptedRenderers system;
        const RendererSelection selection = system.Select("auto", true);
        CHECK(selection.opened && selection.effective == "direct3d11" && !selection.fallback);
        CHECK(selection.attempts.size() == 1 && !selection.attempts[0].failure);
        CHECK(system.events == std::vector<std::string>{"open:direct3d11"});
        CHECK(Contains(RendererResultLine(selection), "effective=direct3d11 fallback=0"));
    }
    {
        ScriptedRenderers system;
        system.failing = {"direct3d11"};
        const RendererSelection selection = system.Select("auto", true);
        CHECK(selection.opened && selection.effective == "software" && selection.fallback);
        CHECK(selection.attempts.size() == 2 && selection.attempts[0].failure && !selection.attempts[1].failure);
        CHECK((system.events == std::vector<std::string>{"open:direct3d11", "discard", "open:software"}));
        const std::string line = RendererResultLine(selection);
        CHECK(Contains(line, "effective=software fallback=1 fallback_reason=direct3d11_create"));
        CHECK(Contains(RendererAttemptLine(selection.attempts[0]), "attempt=direct3d11 result=failed stage=create"));
        CHECK(Contains(RendererAttemptLine(selection.attempts[1]), "attempt=software result=ok"));
    }
    for (const RendererStage stage : {RendererStage::kPin, RendererStage::kProbe, RendererStage::kBackend}) {
        // A failure after the renderer exists (first frame, ImGui backend) is cleaned up before software is tried.
        ScriptedRenderers system;
        system.failing = {"direct3d11"};
        system.stage = stage;
        const RendererSelection selection = system.Select("auto", true);
        CHECK(selection.opened && selection.effective == "software" && selection.fallback);
        CHECK((system.events == std::vector<std::string>{"open:direct3d11", "discard", "open:software"}));
        CHECK(Contains(RendererResultLine(selection), std::string("direct3d11_") + RendererStageName(stage)));
    }
    {
        ScriptedRenderers system;
        system.failing = {"direct3d11", "software"};
        const RendererSelection selection = system.Select("auto", true);
        CHECK(!selection.opened && selection.effective.empty());
        CHECK(selection.attempts.size() == 2);
        CHECK((system.events == std::vector<std::string>{"open:direct3d11", "discard", "open:software", "discard"}));
        CHECK(RendererResultLine(selection) == "Launcher: startup: renderer effective=none");
        const std::string text = RendererFailureText(selection);
        CHECK(Contains(text, "direct3d11: scripted failure") && Contains(text, "software: scripted failure"));
    }
    {
        ScriptedRenderers system;
        const RendererSelection selection = system.Select("software", true);
        CHECK(selection.opened && selection.effective == "software" && !selection.fallback && selection.requested == "software");
        CHECK(system.events == std::vector<std::string>{"open:software"});
        CHECK(Contains(RendererRequestLine("software", true), "requested=software order=software"));
    }
    {
        ScriptedRenderers system;
        system.failing = {"software"};
        const RendererSelection selection = system.Select("software", true);
        CHECK(!selection.opened && selection.attempts.size() == 1);
    }
    {
        // Asking for Direct3D 11 by name is a diagnostic: it does not fall back.
        ScriptedRenderers system;
        system.failing = {"direct3d11"};
        const RendererSelection selection = system.Select("direct3d11", true);
        CHECK(!selection.opened && selection.attempts.size() == 1);
        CHECK((system.events == std::vector<std::string>{"open:direct3d11", "discard"}));
    }
    {
        // Linux: SDL's own choice first, then software.
        ScriptedRenderers system;
        const RendererSelection selection = system.Select("auto", false);
        CHECK(selection.opened && selection.effective == "accelerated" && !selection.fallback);
        CHECK(system.events == std::vector<std::string>{"open:"});
        CHECK(Contains(RendererRequestLine("auto", false), "order=accelerated,software"));
    }
    {
        ScriptedRenderers system;
        system.failing = {""};
        const RendererSelection selection = system.Select("auto", false);
        CHECK(selection.opened && selection.effective == "software" && selection.fallback);
        CHECK((system.events == std::vector<std::string>{"open:", "discard", "open:software"}));
        CHECK(Contains(RendererResultLine(selection), "fallback_reason=accelerated_create"));
    }
    {
        ScriptedRenderers system;
        system.failing = {"", "software"};
        const RendererSelection selection = system.Select("auto", false);
        CHECK(!selection.opened && system.events.size() == 4);
    }
    CHECK(Contains(StartupFailureLine(StartupFailure::kSdlVideo, "x"), "kind=sdl_video"));
    CHECK(Contains(StartupFailureLine(StartupFailure::kNoDisplay, "x"), "kind=no_display"));
    CHECK(Contains(StartupFailureLine(StartupFailure::kWindow, "x"), "kind=window"));
    CHECK(Contains(StartupFailureLine(StartupFailure::kRenderer, "x"), "kind=renderer"));
}

// ---- issue #109: a renderer attempt that never returns ----

// Thrown out of a scripted attempt where a driver would end the process: nothing after it in the attempt runs.
struct ProcessEnded {};

std::string ReadText(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

struct ScriptedModules {
    std::vector<std::string> calls;
    std::vector<std::string> unloadable;
    std::vector<std::pair<std::string, std::string>> loaded_elsewhere;  // module, file already loaded before the pin

    RendererModuleCalls Calls() {
        return {[this](std::string_view module) {
                    calls.push_back("keep:" + std::string(module));
                    for (const std::string& bad : unloadable) {
                        if (bad == module) {
                            return false;
                        }
                    }
                    return true;
                },
                [this](std::string_view module) {
                    calls.push_back("origin:" + std::string(module));
                    for (const auto& [name, file] : loaded_elsewhere) {
                        if (name == module) {
                            return file;
                        }
                    }
                    return std::string();
                }};
    }
};

void TestRendererModulePins() {
    {
        ScriptedModules system;
        const RendererModulePins pins = PinRendererModules("direct3d11", system.Calls());
        CHECK(pins.pinned == 2 && pins.unpinned.empty() && pins.foreign.empty());
        CHECK((system.calls == std::vector<std::string>{"keep:d3d11.dll", "origin:d3d11.dll", "keep:dxgi.dll", "origin:dxgi.dll"}));
    }
    {
        ScriptedModules system;
        system.loaded_elsewhere = {{"dxgi.dll", "C:\\Games\\Dragon's Crown Pro\\dxgi.dll"}};
        const RendererModulePins pins = PinRendererModules("direct3d11", system.Calls());
        CHECK(pins.pinned == 2 && pins.unpinned.empty() && pins.foreign.size() == 1);
        CHECK(pins.foreign[0] == "Launcher: startup: renderer module dxgi.dll is not the system copy: C:\\Games\\Dragon's Crown Pro\\dxgi.dll");
    }
    {
        ScriptedModules system;
        system.unloadable = {"d3d11.dll"};
        const RendererModulePins pins = PinRendererModules("direct3d11", system.Calls());
        CHECK(pins.pinned == 0 && pins.unpinned == "d3d11.dll" && pins.foreign.empty());
        CHECK(system.calls == std::vector<std::string>{"keep:d3d11.dll"});
    }
    {
        ScriptedModules system;
        system.unloadable = {"dxgi.dll"};
        const RendererModulePins pins = PinRendererModules("direct3d11", system.Calls());
        CHECK(pins.pinned == 1 && pins.unpinned == "dxgi.dll");
    }
    for (const char* renderer : {"software", ""}) {
        ScriptedModules system;
        const RendererModulePins pins = PinRendererModules(renderer, system.Calls());
        CHECK(pins.pinned == 0 && pins.unpinned.empty() && system.calls.empty());
    }
    {
        // A system copy that cannot be loaded leaves Direct3D 11 out and the launcher opens with software.
        ScriptedModules system;
        system.unloadable = {"d3d11.dll"};
        std::vector<std::string> events;
        const RendererSelection selection = SelectLauncherRenderer(
            "auto", true,
            [&](std::string_view name) -> std::optional<RendererFailure> {
                events.push_back("open:" + std::string(name));
                const RendererModulePins pins = PinRendererModules(name, system.Calls());
                if (!pins.unpinned.empty()) {
                    return RendererFailure{RendererStage::kPin, "cannot keep " + pins.unpinned + " loaded"};
                }
                return std::nullopt;
            },
            [&] { events.push_back("discard"); });
        CHECK(selection.opened && selection.effective == "software" && selection.fallback);
        CHECK((events == std::vector<std::string>{"open:direct3d11", "discard", "open:software"}));
        CHECK(Contains(RendererResultLine(selection), "fallback_reason=direct3d11_pin"));
        CHECK(Contains(RendererAttemptLine(selection.attempts[0]), "stage=pin reason=cannot keep d3d11.dll loaded"));
    }
}

// Only a folder of these tests directly inside the temporary folder is ever removed.
void RemoveTestFolder(const fs::path& folder) {
    std::error_code ec;
    const fs::path temp = fs::weakly_canonical(fs::temp_directory_path(), ec);
    const fs::path target = fs::weakly_canonical(folder, ec);
    const std::string name = target.filename().string();
    const bool inside_temp = !ec && !temp.empty() && fs::equivalent(target.parent_path(), temp, ec) && !ec;
    if (!inside_temp || name.rfind("dcp launcher issue109", 0) != 0) {
        std::printf("REFUSED to remove %s\n", folder.string().c_str());
        ++g_failures;
        return;
    }
    fs::remove_all(target, ec);
}

struct ScriptedStart {
    explicit ScriptedStart(fs::path file) : marker(std::move(file)) {}

    fs::path marker;
    bool windows = true;
    bool another_instance = false;
    std::vector<std::string> events;
    std::vector<std::string> failing;
    std::optional<std::string> dies;  // the renderer whose attempt ends the process at `dies_at`
    RendererStage dies_at = RendererStage::kCreate;
    std::vector<RendererMarker> seen;  // the file as each attempt found it at its first step

    RendererPlan plan;
    RendererSelection Start(std::string_view requested) {
        plan = PlanLauncherRenderer(requested, windows, ReadRendererMarker(marker),
                                    ReadRendererMarker(marker).state == RendererMarkerState::kStarted && another_instance);
        return SelectLauncherRenderer(
            plan, marker,
            [this](std::string_view name, const RendererStep& reached) -> std::optional<RendererFailure> {
                events.push_back("open:" + std::string(name));
                seen.push_back(ReadRendererMarker(marker));
                for (const RendererStage stage : {RendererStage::kPin, RendererStage::kWindow, RendererStage::kCreate,
                                                  RendererStage::kProbe, RendererStage::kBackend}) {
                    reached(stage);
                    if (dies && name == *dies && stage == dies_at) {
                        throw ProcessEnded{};
                    }
                }
                for (const std::string& bad : failing) {
                    if (bad == name) {
                        return RendererFailure{RendererStage::kProbe, "scripted failure of " + AttemptLabel(name)};
                    }
                }
                return std::nullopt;
            },
            [this] { events.push_back("discard"); });
    }
    bool StartDies(std::string_view requested) {
        try {
            Start(requested);
        } catch (const ProcessEnded&) {
            return true;
        }
        return false;
    }
};

void TestRendererStagesAndPhases() {
    CHECK(std::string(RendererStageName(RendererStage::kWindow)) == "window");
    CHECK(std::string(RendererPhase("direct3d11", RendererStage::kCreate)) == "launcher renderer direct3d11 create");
    CHECK(std::string(RendererPhase("software", RendererStage::kWindow)) == "launcher renderer software window");
    CHECK(std::string(RendererPhase("", RendererStage::kBackend)) == "launcher renderer accelerated imgui_backend");
    // dcp_startup_phase keeps the pointer: the same static string every time.
    CHECK(RendererPhase("direct3d11", RendererStage::kProbe) == RendererPhase("direct3d11", RendererStage::kProbe));
    for (const RendererStage stage : {RendererStage::kPin, RendererStage::kWindow, RendererStage::kCreate, RendererStage::kProbe,
                                      RendererStage::kBackend}) {
        CHECK(Contains(RendererPhase("direct3d11", stage), RendererStageName(stage)));
    }
}

void TestRendererMarkerFormat() {
    const RendererMarker started{RendererMarkerState::kStarted, "direct3d11", "create"};
    CHECK(RendererMarkerText(started) == "state=started renderer=direct3d11 stage=create\n");
    const RendererMarker parsed = ParseRendererMarker(RendererMarkerText(started));
    CHECK(parsed.state == RendererMarkerState::kStarted && parsed.renderer == "direct3d11" && parsed.stage == "create");
    const RendererMarker interrupted = ParseRendererMarker("state=interrupted renderer=accelerated stage=first_frame\r\n");
    CHECK(interrupted.state == RendererMarkerState::kInterrupted && interrupted.renderer == "accelerated");
    for (const char* stale : {"", "graphics card detection started", "state=done renderer=direct3d11", "state=started",
                              "renderer=direct3d11 stage=create", "state=started renderer=direct3d11 garbage"}) {
        CHECK(ParseRendererMarker(stale).state == RendererMarkerState::kNone);
    }
    CHECK(ReadRendererMarker({}).state == RendererMarkerState::kNone);
    CHECK(std::string(kRendererMarker) != kGpuProbeMarker && std::string(kRendererMarker) != "dcp.ini");
}

void TestRendererPlan() {
    const RendererMarker started{RendererMarkerState::kStarted, "direct3d11", "create"};
    const RendererMarker interrupted{RendererMarkerState::kInterrupted, "direct3d11", "create"};
    {
        // No record: Auto keeps Direct3D 11 first, as before.
        const RendererPlan plan = PlanLauncherRenderer("auto", true);
        CHECK(plan.order == LauncherRendererOrder(true) && plan.skipped.empty());
        CHECK(RendererRecoveryLine(plan).empty());
        CHECK(RendererRequestLine(plan) == "Launcher: startup: renderer requested=auto order=direct3d11,software");
        CHECK(RendererRequestLine(plan) == RendererRequestLine("auto", true));
    }
    {
        const RendererPlan plan = PlanLauncherRenderer("auto", true, started, false);
        CHECK((plan.order == std::vector<std::string_view>{"software"}) && plan.skipped == "direct3d11");
        CHECK(RendererRecoveryLine(plan) == "Launcher: startup: renderer skipped=direct3d11 reason=last_start_unfinished "
                                            "unfinished=direct3d11_create file=launcher_renderer.pending");
        CHECK(RendererRequestLine(plan) == "Launcher: startup: renderer requested=auto order=software");
        CHECK(EarlierInterruption(plan) && EarlierInterruption(plan)->state == RendererMarkerState::kInterrupted);
    }
    {
        const RendererPlan plan = PlanLauncherRenderer("auto", true, started, true);
        CHECK(plan.skipped == "direct3d11" && Contains(RendererRecoveryLine(plan), "reason=another_instance_running"));
        CHECK(!EarlierInterruption(plan));
    }
    {
        const RendererPlan plan = PlanLauncherRenderer("auto", true, interrupted, true);
        CHECK(plan.skipped == "direct3d11" && Contains(RendererRecoveryLine(plan), "reason=earlier_start_unfinished"));
        CHECK(EarlierInterruption(plan).has_value());
    }
    {
        // A renderer asked for by name is tried whatever the record says.
        const RendererPlan d3d = PlanLauncherRenderer("direct3d11", true, interrupted, false);
        CHECK((d3d.order == std::vector<std::string_view>{"direct3d11"}) && d3d.skipped.empty());
        const RendererPlan software = PlanLauncherRenderer("software", true, interrupted, false);
        CHECK((software.order == std::vector<std::string_view>{"software"}) && software.skipped.empty());
    }
    {
        // Linux: SDL's own accelerated choice is the one left out.
        const RendererMarker accelerated{RendererMarkerState::kStarted, "accelerated", "first_frame"};
        const RendererPlan plan = PlanLauncherRenderer("auto", false, accelerated, false);
        CHECK((plan.order == std::vector<std::string_view>{"software"}) && plan.skipped == "accelerated");
        CHECK(Contains(RendererRecoveryLine(plan), "unfinished=accelerated_first_frame"));
    }
    for (const bool is_windows : {true, false}) {
        for (const RendererMarker& found : {started, interrupted}) {
            for (const char* request : {"auto", "software", "direct3d11"}) {
                CHECK(!PlanLauncherRenderer(request, is_windows, found, false).order.empty());
            }
        }
    }
}

void TestInterruptedRendererRecovery() {
    // A first start: no user folder, no dcp.ini, a path with spaces, Auto.
    const fs::path folder = fs::temp_directory_path() / "dcp launcher issue109 tests";
    RemoveTestFolder(folder);
    const fs::path user = folder / "Program Files (x86)" / "Dragon's Crown Pro PC" / "user";
    const fs::path marker = user / kRendererMarker;
    CHECK(!fs::exists(user));

    {
        // Direct3D 11 works: recorded step by step while it opens, gone once it returned.
        std::vector<std::string> stages;
        const RendererSelection selection = SelectLauncherRenderer(
            PlanLauncherRenderer("auto", true, ReadRendererMarker(marker)), marker,
            [&](std::string_view name, const RendererStep& reached) -> std::optional<RendererFailure> {
                CHECK(name == "direct3d11");
                for (const RendererStage stage : {RendererStage::kPin, RendererStage::kWindow, RendererStage::kCreate,
                                                  RendererStage::kProbe, RendererStage::kBackend}) {
                    reached(stage);
                    const RendererMarker now = ReadRendererMarker(marker);
                    CHECK(now.state == RendererMarkerState::kStarted && now.renderer == "direct3d11");
                    stages.push_back(now.stage);
                }
                return std::nullopt;
            },
            [] { CHECK(false); });
        CHECK(selection.opened && selection.effective == "direct3d11" && !selection.fallback && !selection.marker_unwritable);
        CHECK((stages == std::vector<std::string>{"pin", "window", "create", "first_frame", "imgui_backend"}));
        CHECK(fs::is_directory(user) && !fs::exists(marker));
        CHECK(Contains(RendererResultLine(selection), "effective=direct3d11 fallback=0") &&
              !Contains(RendererResultLine(selection), "skipped="));
    }
    {
        // A failure Direct3D 11 returns, after part of it opened: released, then software, which writes nothing; the next
        // start tries Direct3D 11 again.
        ScriptedStart start{marker};
        start.failing = {"direct3d11"};
        const RendererSelection selection = start.Start("auto");
        CHECK(selection.opened && selection.effective == "software" && selection.fallback);
        CHECK((start.events == std::vector<std::string>{"open:direct3d11", "discard", "open:software"}));
        CHECK(start.seen.size() == 2 && start.seen[0].state == RendererMarkerState::kStarted &&
              start.seen[1].state == RendererMarkerState::kNone);
        CHECK(!fs::exists(marker) && Contains(RendererResultLine(selection), "fallback_reason=direct3d11_first_frame"));
        ScriptedStart next{marker};
        CHECK(next.Start("auto").effective == "direct3d11" && next.events.front() == "open:direct3d11");
    }
    {
        // The reported failure: the Direct3D 11 attempt never returns. Before the fix every start tried it again.
        ScriptedStart first{marker};
        first.dies = "direct3d11";
        CHECK(first.StartDies("auto"));
        CHECK((first.events == std::vector<std::string>{"open:direct3d11"}));
        const RendererMarker left = ReadRendererMarker(marker);
        CHECK(left.state == RendererMarkerState::kStarted && left.renderer == "direct3d11" && left.stage == "create");

        // The next start opens with software and keeps the record.
        ScriptedStart second{marker};
        second.dies = "direct3d11";
        const RendererSelection recovered = second.Start("auto");
        CHECK(recovered.opened && recovered.effective == "software" && !recovered.fallback && recovered.skipped == "direct3d11");
        CHECK((second.events == std::vector<std::string>{"open:software"}));
        CHECK(Contains(RendererRecoveryLine(second.plan), "reason=last_start_unfinished unfinished=direct3d11_create"));
        CHECK(Contains(RendererResultLine(recovered), "effective=software fallback=0 skipped=direct3d11"));
        const RendererMarker kept = ReadRendererMarker(marker);
        CHECK(kept.state == RendererMarkerState::kInterrupted && kept.stage == "create");

        // And every start after it, without trying Direct3D 11 again: no start fails in turn.
        for (int i = 0; i < 3; ++i) {
            ScriptedStart later{marker};
            later.dies = "direct3d11";
            const RendererSelection selection = later.Start("auto");
            CHECK(selection.effective == "software" && (later.events == std::vector<std::string>{"open:software"}));
            CHECK(Contains(RendererRecoveryLine(later.plan), "reason=earlier_start_unfinished"));
            CHECK(ReadRendererMarker(marker).state == RendererMarkerState::kInterrupted);
        }
        // Software recovery mode leaves the record alone.
        ScriptedStart software{marker};
        CHECK(software.Start("software").effective == "software" && ReadRendererMarker(marker).state == RendererMarkerState::kInterrupted);
        // Direct3D 11 asked for by name: a returned failure keeps the record, an opened one clears it.
        ScriptedStart failing{marker};
        failing.failing = {"direct3d11"};
        CHECK(!failing.Start("direct3d11").opened && ReadRendererMarker(marker).state == RendererMarkerState::kInterrupted);
        ScriptedStart dying{marker};
        dying.dies = "direct3d11";
        dying.dies_at = RendererStage::kBackend;
        CHECK(dying.StartDies("direct3d11"));
        CHECK(ReadRendererMarker(marker).state == RendererMarkerState::kStarted && ReadRendererMarker(marker).stage == "imgui_backend");
        ScriptedStart after{marker};
        CHECK(after.Start("auto").effective == "software" && ReadRendererMarker(marker).stage == "imgui_backend");
        ScriptedStart retry{marker};
        CHECK(retry.Start("direct3d11").effective == "direct3d11" && !fs::exists(marker));
        ScriptedStart restored{marker};
        CHECK(restored.Start("auto").effective == "direct3d11" && restored.plan.skipped.empty());
    }
    {
        // A record another running copy may still be writing: software for this start only, the record stays as it is.
        CHECK(WriteRendererMarker(marker, {RendererMarkerState::kStarted, "direct3d11", "window"}));
        ScriptedStart start{marker};
        start.another_instance = true;
        CHECK(start.Start("auto").effective == "software" && (start.events == std::vector<std::string>{"open:software"}));
        CHECK(ReadRendererMarker(marker).state == RendererMarkerState::kStarted);
        RemoveRendererMarker(marker);
        ScriptedStart next{marker};
        CHECK(next.Start("auto").effective == "direct3d11");
    }
    {
        // Every renderer fails after a skip: the message names the skipped one too.
        CHECK(WriteRendererMarker(marker, {RendererMarkerState::kInterrupted, "direct3d11", "create"}));
        ScriptedStart start{marker};
        start.failing = {"software"};
        const RendererSelection selection = start.Start("auto");
        CHECK(!selection.opened && RendererResultLine(selection) == "Launcher: startup: renderer effective=none");
        const std::string text = RendererFailureText(selection);
        CHECK(Contains(text, "direct3d11: skipped") && Contains(text, "software: scripted failure"));
        CHECK((start.events == std::vector<std::string>{"open:software", "discard"}));
        RemoveRendererMarker(marker);
    }
    {
        // Linux: the accelerated attempt is recorded and skipped the same way.
        ScriptedStart first{marker};
        first.windows = false;
        first.dies = "";
        first.dies_at = RendererStage::kProbe;
        CHECK(first.StartDies("auto") && ReadRendererMarker(marker).renderer == "accelerated");
        ScriptedStart second{marker};
        second.windows = false;
        CHECK(second.Start("auto").effective == "software" && second.plan.skipped == "accelerated");
        RemoveRendererMarker(marker);
    }
    {
        // No marker file (Android, page screenshots): a file left in the folder is not read and nothing is written.
        CHECK(WriteRendererMarker(marker, {RendererMarkerState::kInterrupted, "direct3d11", "create"}));
        const std::string before = ReadText(marker);
        ScriptedStart start{fs::path()};
        CHECK(start.Start("auto").effective == "direct3d11" && start.seen.front().state == RendererMarkerState::kNone);
        CHECK(ReadText(marker) == before);
        RemoveRendererMarker(marker);
    }
    {
        // A record that cannot be written never keeps the launcher from opening.
        const fs::path blocked = folder / "not a folder";
        { std::ofstream(blocked) << "file\n"; }
        ScriptedStart start{blocked / kRendererMarker};
        const RendererSelection selection = start.Start("auto");
        CHECK(selection.opened && selection.effective == "direct3d11" && selection.marker_unwritable);
    }
    {
        // The game's settings next to the record are never touched.
        const fs::path settings = user / "dcp.ini";
        { std::ofstream(settings, std::ios::binary) << "renderer=vulkan13\nlauncher_renderer=x\n"; }
        ScriptedStart first{marker};
        first.dies = "direct3d11";
        CHECK(first.StartDies("auto"));
        ScriptedStart second{marker};
        CHECK(second.Start("auto").effective == "software");
        CHECK(ReadText(settings) == "renderer=vulkan13\nlauncher_renderer=x\n");
    }
    RemoveTestFolder(folder);
    CHECK(!fs::exists(folder));
}

// ---- Vulkan probe ----

struct ScriptedVulkan final : probe::Source {
    bool loader = true;
    bool entry_points = true;
    bool version_ok = true;
    uint32_t version = probe::MakeVersion(1, 3);
    probe::InstanceOutcome instance = probe::InstanceOutcome::Created;
    bool enumerates = true;
    std::vector<probe::Device> devices;
    int code = 0;
    std::vector<std::string> calls;

    bool OpenLoader() override { calls.push_back("loader"); return loader; }
    bool LoadEntryPoints() override { calls.push_back("entry"); return entry_points; }
    bool QueryInstanceVersion(uint32_t& out, int& result) override {
        calls.push_back("version");
        out = version;
        result = version_ok ? 0 : code;
        return version_ok;
    }
    probe::InstanceOutcome CreateInstance(int& result) override {
        calls.push_back("instance");
        result = instance == probe::InstanceOutcome::Created ? 0 : code;
        return instance;
    }
    bool EnumerateDevices(std::vector<probe::Device>& out, int& result) override {
        calls.push_back("devices");
        result = enumerates ? 0 : code;
        if (enumerates) {
            out = devices;
        }
        return enumerates;
    }
};

constexpr uint32_t kRequired = probe::MakeVersion(1, 3);

void TestVulkanProbe() {
    {
        ScriptedVulkan vulkan;
        vulkan.devices = {{"AMD Radeon RX 580", true}};
        const probe::Report report = probe::Run(vulkan, kRequired);
        CHECK(report.available() && report.usable_count() == 1);
        CHECK(probe::UsableNames(report, 16) == std::vector<std::string>{"AMD Radeon RX 580"});
        CHECK(probe::Describe(report, kRequired).cause.empty());
    }
    {
        ScriptedVulkan vulkan;
        vulkan.loader = false;
        const probe::Report report = probe::Run(vulkan, kRequired);
        CHECK(report.status == probe::Status::LoaderMissing && report.devices.empty());
        CHECK(vulkan.calls == std::vector<std::string>{"loader"});
        CHECK(Contains(probe::Describe(report, kRequired).cause, "not installed"));
    }
    {
        ScriptedVulkan vulkan;
        vulkan.entry_points = false;
        const probe::Report report = probe::Run(vulkan, kRequired);
        CHECK(report.status == probe::Status::EntryPointMissing);
        CHECK((vulkan.calls == std::vector<std::string>{"loader", "entry"}));
    }
    {
        // vkEnumerateInstanceVersion missing: the source answers 1.0.
        ScriptedVulkan vulkan;
        vulkan.version = probe::MakeVersion(1, 0);
        const probe::Report report = probe::Run(vulkan, kRequired);
        CHECK(report.status == probe::Status::ApiTooOld && report.api_version == probe::MakeVersion(1, 0));
        CHECK((vulkan.calls == std::vector<std::string>{"loader", "entry", "version"}));
        CHECK(Contains(probe::Describe(report, kRequired).cause, "supports only 1.0, but Vulkan 1.3"));
    }
    for (const uint32_t minor : {1u, 2u}) {
        // An old runtime never reaches instance creation, so nothing can assert or end the process.
        ScriptedVulkan vulkan;
        vulkan.version = probe::MakeVersion(1, minor);
        vulkan.devices = {{"Integrated GPU", true}};
        const probe::Report report = probe::Run(vulkan, kRequired);
        CHECK(report.status == probe::Status::ApiTooOld && report.devices.empty());
        CHECK(vulkan.calls.size() == 3);
        CHECK(Contains(probe::Describe(report, kRequired).cause, "supports only 1." + std::to_string(minor)));
        CHECK(Contains(probe::SummaryLine(report), "status=api_too_old api=1." + std::to_string(minor)));
    }
    {
        ScriptedVulkan vulkan;
        vulkan.version = probe::MakeVersion(1, 3) | 275; // a 1.3 patch level is still 1.3
        vulkan.devices = {{"GPU", true}};
        CHECK(probe::Run(vulkan, kRequired).available());
        vulkan.version = probe::MakeVersion(1, 4);
        CHECK(probe::Run(vulkan, kRequired).available());
    }
    {
        ScriptedVulkan vulkan;
        vulkan.version_ok = false;
        vulkan.code = -3;
        const probe::Report report = probe::Run(vulkan, kRequired);
        CHECK(report.status == probe::Status::VersionQueryFailed && report.code == -3);
        CHECK(Contains(probe::Describe(report, kRequired).cause, "error -3"));
    }
    {
        ScriptedVulkan vulkan;
        vulkan.instance = probe::InstanceOutcome::IncompatibleDriver;
        vulkan.code = -9;
        const probe::Report report = probe::Run(vulkan, kRequired);
        CHECK(report.status == probe::Status::NoDriver);
        CHECK(Contains(probe::Describe(report, kRequired).cause, "No Vulkan graphics driver"));
    }
    {
        ScriptedVulkan vulkan;
        vulkan.instance = probe::InstanceOutcome::Failed;
        vulkan.code = -3;
        const probe::Report report = probe::Run(vulkan, kRequired);
        CHECK(report.status == probe::Status::InstanceFailed && report.code == -3);
        CHECK(vulkan.calls.back() == "instance");
    }
    {
        ScriptedVulkan vulkan;
        vulkan.enumerates = false;
        vulkan.code = -4;
        const probe::Report report = probe::Run(vulkan, kRequired);
        CHECK(report.status == probe::Status::EnumerationFailed && report.devices.empty() && report.code == -4);
    }
    {
        ScriptedVulkan vulkan; // zero devices
        const probe::Report report = probe::Run(vulkan, kRequired);
        CHECK(report.status == probe::Status::NoDriver && probe::UsableNames(report, 16).empty());
    }
    {
        // Devices that lack the extensions or features the game needs: found, not usable.
        ScriptedVulkan vulkan;
        vulkan.devices = {{"Old GPU", false}, {"Older GPU", false}};
        const probe::Report report = probe::Run(vulkan, kRequired);
        CHECK(report.status == probe::Status::NoUsableDevice && report.devices.size() == 2 && report.usable_count() == 0);
        CHECK(Contains(probe::Describe(report, kRequired).cause, "No graphics card here supports Vulkan 1.3"));
    }
    {
        ScriptedVulkan vulkan;
        vulkan.devices = {{"Integrated", false}, {"NVIDIA GeForce RTX 4070", true}, {"NVIDIA GeForce RTX 4070", true},
                          {"AMD Radeon 780M", true}};
        const probe::Report report = probe::Run(vulkan, kRequired);
        CHECK(report.available() && report.usable_count() == 3);
        CHECK((probe::UsableNames(report, 16) == std::vector<std::string>{"NVIDIA GeForce RTX 4070", "AMD Radeon 780M"}));
        CHECK(probe::UsableNames(report, 1).size() == 1);
        const std::string line = probe::SummaryLine(report);
        CHECK(Contains(line, "status=available") && Contains(line, "devices=4 usable=3"));
        CHECK(!Contains(line, "NVIDIA") && !Contains(line, "AMD"));
    }
    for (const probe::Status status :
         {probe::Status::LoaderMissing, probe::Status::EntryPointMissing, probe::Status::VersionQueryFailed, probe::Status::ApiTooOld,
          probe::Status::NoDriver, probe::Status::InstanceFailed, probe::Status::EnumerationFailed, probe::Status::NoUsableDevice}) {
        probe::Report report;
        report.status = status;
        const probe::Problem problem = probe::Describe(report, kRequired);
        CHECK(!problem.cause.empty() && !problem.advice.empty());
    }
}

// ---- graphics card detection ----

DcpGpuProbe Answer(probe::Status status, std::vector<std::string> names) {
    DcpGpuProbe result{};
    result.status = static_cast<int>(status);
    for (const std::string& name : names) {
        std::snprintf(result.names[result.count++], sizeof(result.names[0]), "%s", name.c_str());
    }
    return result;
}

void TestGraphicsCards() {
    const fs::path folder = fs::temp_directory_path() / "dcp_launcher_startup_tests";
    fs::remove_all(folder);
    fs::create_directories(folder);
    const fs::path marker = folder / kGpuProbeMarker;

    {
        bool marked_while_probing = false;
        int before = 0;
        const GraphicsCards cards = DetectGraphicsCards(
            false, marker, [&] { ++before; },
            [&] {
                marked_while_probing = fs::exists(marker);
                return Answer(probe::Status::Available, {"AMD Radeon RX 580", "", "Intel(R) UHD Graphics 630"});
            });
        CHECK(marked_while_probing && !fs::exists(marker) && before == 1);
        CHECK(cards.state == GraphicsCards::State::kProbed && cards.vulkan == probe::Status::Available);
        CHECK((cards.names == std::vector<std::string>{"AMD Radeon RX 580", "Intel(R) UHD Graphics 630"}));
        CHECK(std::string(GraphicsCardsProblem(cards)).empty());
    }
    {
        // Vulkan 1.1 only: the list is empty, the launcher says why, and the marker is gone.
        const GraphicsCards cards =
            DetectGraphicsCards(false, marker, nullptr, [] { return Answer(probe::Status::ApiTooOld, {}); });
        CHECK(cards.state == GraphicsCards::State::kProbed && cards.names.empty() && !fs::exists(marker));
        CHECK(std::string(GraphicsCardsProblem(cards)) == "This system does not support Vulkan 1.1");
    }
    {
        const GraphicsCards cards =
            DetectGraphicsCards(false, marker, nullptr, [] { return Answer(probe::Status::LoaderMissing, {}); });
        CHECK(cards.names.empty() && std::string(GraphicsCardsProblem(cards)) == "Vulkan is not available on this system");
    }
    {
        const GraphicsCards cards =
            DetectGraphicsCards(false, marker, nullptr, [] { return Answer(probe::Status::NoUsableDevice, {}); });
        CHECK(std::string(GraphicsCardsProblem(cards)) == "No graphics card found");
    }
    {
        // Software recovery never touches Vulkan.
        int probes = 0;
        const GraphicsCards cards = DetectGraphicsCards(true, marker, nullptr, [&] { ++probes; return Answer(probe::Status::Available, {"X"}); });
        CHECK(probes == 0 && cards.state == GraphicsCards::State::kSkipped && cards.names.empty() && !fs::exists(marker));
        CHECK(Contains(GraphicsCardsProblem(cards), "software recovery mode"));
    }
    {
        // A probe that never returned left its marker: the next start does not ask the driver again.
        { std::ofstream(marker) << "left behind\n"; }
        int probes = 0;
        const GraphicsCards cards = DetectGraphicsCards(false, marker, nullptr, [&] { ++probes; return Answer(probe::Status::Available, {"X"}); });
        CHECK(probes == 0 && cards.state == GraphicsCards::State::kInterrupted && fs::exists(marker));
        CHECK(Contains(GraphicsCardsProblem(cards), "did not finish last time"));
        fs::remove(marker);
    }
    fs::remove_all(folder);
}

// The probe freezes the UI thread, so it waits for a few complete frames after the window is shown.
void TestProbeWaitsForShownFrames() {
    CHECK(!GraphicsProbeDue(0, 0.0) && !GraphicsProbeDue(1, 0.02));
    CHECK(!GraphicsProbeDue(kProbeAfterFrames - 1, kProbeAfterSeconds + 1.0));
    CHECK(!GraphicsProbeDue(kProbeAfterFrames + 100, kProbeAfterSeconds - 0.001));
    CHECK(GraphicsProbeDue(kProbeAfterFrames, kProbeAfterSeconds));
    CHECK(GraphicsProbeDue(kProbeAfterFrames + 1, kProbeAfterSeconds + 3.0));
}

} // namespace

int main() {
    TestRendererValues();
    TestRendererOrder();
    TestRendererSelection();
    TestRendererModulePins();
    TestRendererStagesAndPhases();
    TestRendererMarkerFormat();
    TestRendererPlan();
    TestInterruptedRendererRecovery();
    TestVulkanProbe();
    TestGraphicsCards();
    TestProbeWaitsForShownFrames();
    std::printf("%d checks, %d failed\n", g_checks, g_failures);
    std::printf("GROUP|launcher-startup-logic|%s\n", g_failures == 0 ? "PASS" : "FAIL");
    return g_failures ? 1 : 0;
}
