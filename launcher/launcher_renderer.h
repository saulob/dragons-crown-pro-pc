#pragma once

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <functional>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace dcp {

inline constexpr std::string_view kLauncherRendererAuto = "auto";
inline constexpr std::string_view kLauncherRendererSoftware = "software";
inline constexpr std::string_view kLauncherRendererDirect3D11 = "direct3d11";

// The --launcher-renderer values: Direct3D 11 exists on Windows only.
inline std::optional<std::string_view> ParseLauncherRenderer(std::string_view value, bool windows) {
    if (value == kLauncherRendererAuto || value == kLauncherRendererSoftware) {
        return value;
    }
    if (windows && value == kLauncherRendererDirect3D11) {
        return value;
    }
    return std::nullopt;
}

// SDL renderer names to try in order; an empty name lets SDL pick its first working renderer. A renderer asked for by
// name is the only one tried.
inline std::vector<std::string_view> LauncherRendererOrder(bool windows, std::string_view request = kLauncherRendererAuto) {
    if (request == kLauncherRendererSoftware) {
        return {kLauncherRendererSoftware};
    }
    if (windows && request == kLauncherRendererDirect3D11) {
        return {kLauncherRendererDirect3D11};
    }
    if (windows) {
        return {kLauncherRendererDirect3D11, kLauncherRendererSoftware};
    }
    return {"", kLauncherRendererSoftware};
}

// System modules a renderer loads that must stay mapped until the process exits. SDL unloads d3d11.dll right after the
// device's last Release, while an NVIDIA driver thread can still be returning through it (issue #45).
inline std::vector<std::string_view> RendererModulesToPin(std::string_view renderer) {
    if (renderer == "direct3d11") {
        return {"d3d11.dll", "dxgi.dll"};
    }
    return {};
}

// The host's system calls for one module; tests script them.
struct RendererModuleCalls {
    std::function<bool(std::string_view)> keep;                 // load the system folder's copy and pin it
    std::function<std::string(std::string_view)> foreign_path;  // the loaded file when it is not the system folder's
};

struct RendererModulePins {
    int pinned = 0;
    std::string unpinned;               // the first module that could not be kept loaded; empty when all were
    std::vector<std::string> foreign;   // log lines of kept modules that are not the system copy
};

inline std::string RendererForeignModuleLine(std::string_view module, std::string_view path) {
    return "Launcher: startup: renderer module " + std::string(module) + " is not the system copy: " + std::string(path);
}

inline RendererModulePins PinRendererModules(std::string_view renderer, const RendererModuleCalls& calls) {
    RendererModulePins result;
    for (const std::string_view module : RendererModulesToPin(renderer)) {
        if (!calls.keep(module)) {
            result.unpinned = std::string(module);
            return result;
        }
        ++result.pinned;
        if (const std::string path = calls.foreign_path(module); !path.empty()) {
            result.foreign.push_back(RendererForeignModuleLine(module, path));
        }
    }
    return result;
}

enum class RendererStage { kPin, kWindow, kCreate, kProbe, kBackend };

inline const char* RendererStageName(RendererStage stage) {
    switch (stage) {
    case RendererStage::kPin: return "pin";
    case RendererStage::kWindow: return "window";
    case RendererStage::kCreate: return "create";
    case RendererStage::kProbe: return "first_frame";
    case RendererStage::kBackend: return "imgui_backend";
    }
    return "unknown";
}

// The startup phase of a crash report while an attempt runs a step. Static strings: dcp_startup_phase keeps the pointer.
inline const char* RendererPhase(std::string_view name, RendererStage stage) {
    static constexpr const char* kPhases[3][5] = {
        {"launcher renderer direct3d11 pin", "launcher renderer direct3d11 window", "launcher renderer direct3d11 create",
         "launcher renderer direct3d11 first_frame", "launcher renderer direct3d11 imgui_backend"},
        {"launcher renderer software pin", "launcher renderer software window", "launcher renderer software create",
         "launcher renderer software first_frame", "launcher renderer software imgui_backend"},
        {"launcher renderer accelerated pin", "launcher renderer accelerated window", "launcher renderer accelerated create",
         "launcher renderer accelerated first_frame", "launcher renderer accelerated imgui_backend"}};
    const int row = name == kLauncherRendererDirect3D11 ? 0 : name == kLauncherRendererSoftware ? 1 : 2;
    return kPhases[row][static_cast<int>(stage)];
}

struct RendererFailure {
    RendererStage stage = RendererStage::kCreate;
    std::string reason;
};

struct RendererAttempt {
    std::string name;
    std::optional<RendererFailure> failure;
};

struct RendererSelection {
    std::string requested;
    std::vector<RendererAttempt> attempts;
    std::string effective;
    bool opened = false;
    bool fallback = false;
    std::string skipped;             // the renderer Auto left out (RendererPlan::skipped)
    bool marker_unwritable = false;  // the recovery file could not be written
};

inline std::string AttemptLabel(std::string_view name) {
    return name.empty() ? "accelerated" : std::string(name);
}

// A driver that ends the process or hangs inside an attempt returns no failure, so no fallback follows it. While an
// accelerated attempt runs, this file in the user folder names it and its step; a start that finds it left behind leaves
// that renderer out of Auto from then on. The renderer comes back when an attempt asked for by name opens, or when the
// file is deleted.
inline constexpr char kRendererMarker[] = "launcher_renderer.pending";

enum class RendererMarkerState { kNone, kStarted, kInterrupted };

struct RendererMarker {
    RendererMarkerState state = RendererMarkerState::kNone;
    std::string renderer;  // AttemptLabel of the attempt
    std::string stage;     // RendererStageName of the last step it began
};

// Software rendering has no graphics driver to lose the process in.
inline bool RendererNeedsMarker(std::string_view name) {
    return name != kLauncherRendererSoftware;
}

inline std::string RendererMarkerText(const RendererMarker& marker) {
    return std::string("state=") + (marker.state == RendererMarkerState::kInterrupted ? "interrupted" : "started") +
           " renderer=" + marker.renderer + " stage=" + marker.stage + "\n";
}

// Anything but a marker RendererMarkerText wrote reads as none.
inline RendererMarker ParseRendererMarker(std::string_view text) {
    RendererMarker marker;
    std::istringstream words{std::string(text)};
    std::string word;
    while (words >> word) {
        const size_t equals = word.find('=');
        if (equals == std::string::npos) {
            return {};
        }
        const std::string key = word.substr(0, equals), value = word.substr(equals + 1);
        if (key == "state") {
            marker.state = value == "started"       ? RendererMarkerState::kStarted
                           : value == "interrupted" ? RendererMarkerState::kInterrupted
                                                    : RendererMarkerState::kNone;
        } else if (key == "renderer") {
            marker.renderer = value;
        } else if (key == "stage") {
            marker.stage = value;
        }
    }
    if (marker.state == RendererMarkerState::kNone || marker.renderer.empty()) {
        return {};
    }
    return marker;
}

inline RendererMarker ReadRendererMarker(const std::filesystem::path& file) {
    std::error_code ec;
    if (file.empty() || !std::filesystem::is_regular_file(file, ec)) {
        return {};
    }
    std::ifstream in(file, std::ios::binary);
    std::string text;
    std::getline(in, text);
    return ParseRendererMarker(text);
}

// The user folder does not exist yet on a first start.
inline bool WriteRendererMarker(const std::filesystem::path& file, const RendererMarker& marker) {
    std::error_code ec;
    if (file.has_parent_path()) {
        std::filesystem::create_directories(file.parent_path(), ec);
    }
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out << RendererMarkerText(marker);
    out.close();
    return static_cast<bool>(out);
}

inline void RemoveRendererMarker(const std::filesystem::path& file) {
    std::error_code ec;
    std::filesystem::remove(file, ec);
}

struct RendererPlan {
    std::string requested;
    std::vector<std::string_view> order;
    RendererMarker found;           // the file as this start found it
    bool another_instance = false;  // another copy of the program runs: a started attempt may be its own, still going on
    std::string skipped;            // the renderer Auto left out, by AttemptLabel; empty when none was
};

// The order for `requested`, less the accelerated renderer when `found` names an attempt that never returned. A renderer
// asked for by name is always tried.
inline RendererPlan PlanLauncherRenderer(std::string_view requested, bool windows, const RendererMarker& found = {},
                                         bool another_instance = false) {
    RendererPlan plan;
    plan.requested = std::string(requested);
    plan.order = LauncherRendererOrder(windows, requested);
    plan.found = found;
    plan.another_instance = another_instance;
    if (requested != kLauncherRendererAuto || found.state == RendererMarkerState::kNone) {
        return plan;
    }
    for (const std::string_view name : plan.order) {
        if (RendererNeedsMarker(name)) {
            plan.skipped = AttemptLabel(name);
        }
    }
    plan.order.erase(std::remove_if(plan.order.begin(), plan.order.end(), RendererNeedsMarker), plan.order.end());
    return plan;
}

// The interruption a start keeps on record: one found as such, or a started attempt no other running copy can own.
inline std::optional<RendererMarker> EarlierInterruption(const RendererPlan& plan) {
    if (plan.found.state == RendererMarkerState::kNone ||
        (plan.found.state == RendererMarkerState::kStarted && plan.another_instance)) {
        return std::nullopt;
    }
    RendererMarker kept = plan.found;
    kept.state = RendererMarkerState::kInterrupted;
    return kept;
}

// An attempt calls it as it begins each step.
using RendererStep = std::function<void(RendererStage)>;

// Tries the renderers of `plan` until `open` accepts one. A failed attempt is followed by `discard`: whatever it left open
// must be gone before the next one starts. With a `marker` file, each accelerated attempt is recorded in it, step by step,
// until it returns.
inline RendererSelection SelectLauncherRenderer(
    const RendererPlan& plan, const std::filesystem::path& marker,
    const std::function<std::optional<RendererFailure>(std::string_view, const RendererStep&)>& open,
    const std::function<void()>& discard) {
    RendererSelection selection;
    selection.requested = plan.requested;
    selection.skipped = plan.skipped;
    const auto write = [&](const RendererMarker& state) {
        if (!WriteRendererMarker(marker, state)) {
            selection.marker_unwritable = true;
        }
    };
    const std::optional<RendererMarker> earlier = marker.empty() ? std::nullopt : EarlierInterruption(plan);
    if (earlier && !plan.skipped.empty()) {
        write(*earlier);
    }
    for (size_t i = 0; i < plan.order.size(); ++i) {
        const std::string_view name = plan.order[i];
        const bool recorded = !marker.empty() && RendererNeedsMarker(name);
        RendererMarker running{RendererMarkerState::kStarted, AttemptLabel(name), RendererStageName(RendererStage::kPin)};
        if (recorded) {
            write(running);
        }
        const RendererStep reached = [&](RendererStage stage) {
            if (recorded && running.stage != RendererStageName(stage)) {
                running.stage = RendererStageName(stage);
                write(running);
            }
        };
        RendererAttempt attempt{std::string(name), open(name, reached)};
        const bool failed = attempt.failure.has_value();
        if (recorded) {
            if (failed && earlier) {
                write(*earlier);
            } else {
                RemoveRendererMarker(marker);
            }
        }
        selection.attempts.push_back(std::move(attempt));
        if (!failed) {
            selection.effective = AttemptLabel(name);
            selection.opened = true;
            selection.fallback = i > 0;
            return selection;
        }
        discard();
    }
    return selection;
}

inline RendererSelection SelectLauncherRenderer(std::string_view requested, bool windows,
                                                const std::function<std::optional<RendererFailure>(std::string_view)>& open,
                                                const std::function<void()>& discard) {
    return SelectLauncherRenderer(
        PlanLauncherRenderer(requested, windows), {}, [&](std::string_view name, const RendererStep&) { return open(name); },
        discard);
}

inline std::string RendererRequestLine(const RendererPlan& plan) {
    std::string order;
    for (const std::string_view name : plan.order) {
        order += (order.empty() ? "" : ",") + AttemptLabel(name);
    }
    return "Launcher: startup: renderer requested=" + plan.requested + " order=" + order;
}

inline std::string RendererRequestLine(std::string_view requested, bool windows) {
    return RendererRequestLine(PlanLauncherRenderer(requested, windows));
}

// Why Auto left a renderer out; empty when it did not.
inline std::string RendererRecoveryLine(const RendererPlan& plan) {
    if (plan.skipped.empty()) {
        return {};
    }
    const char* reason = plan.found.state == RendererMarkerState::kInterrupted ? "earlier_start_unfinished"
                         : plan.another_instance                               ? "another_instance_running"
                                                                               : "last_start_unfinished";
    return "Launcher: startup: renderer skipped=" + plan.skipped + " reason=" + reason + " unfinished=" + plan.found.renderer +
           "_" + (plan.found.stage.empty() ? "unknown" : plan.found.stage) + " file=" + kRendererMarker;
}

inline std::string RendererAttemptLine(const RendererAttempt& attempt) {
    std::string line = "Launcher: startup: renderer attempt=" + AttemptLabel(attempt.name);
    if (!attempt.failure) {
        return line + " result=ok";
    }
    return line + " result=failed stage=" + RendererStageName(attempt.failure->stage) + " reason=" + attempt.failure->reason;
}

inline std::string RendererResultLine(const RendererSelection& selection) {
    if (!selection.opened) {
        return "Launcher: startup: renderer effective=none";
    }
    std::string line = "Launcher: startup: renderer effective=" + selection.effective + " fallback=" + (selection.fallback ? "1" : "0");
    if (selection.fallback) {
        const RendererAttempt& first = selection.attempts.front();
        line += " fallback_reason=" + AttemptLabel(first.name) + "_" + RendererStageName(first.failure->stage);
    }
    if (!selection.skipped.empty()) {
        line += " skipped=" + selection.skipped;
    }
    return line;
}

// Which part of the launcher's own startup failed, for the log.
enum class StartupFailure { kSdlVideo, kNoDisplay, kWindow, kRenderer };

inline const char* StartupFailureName(StartupFailure failure) {
    switch (failure) {
    case StartupFailure::kSdlVideo: return "sdl_video";
    case StartupFailure::kNoDisplay: return "no_display";
    case StartupFailure::kWindow: return "window";
    case StartupFailure::kRenderer: return "renderer";
    }
    return "unknown";
}

inline std::string StartupFailureLine(StartupFailure failure, std::string_view detail) {
    return std::string("Launcher: startup: failed kind=") + StartupFailureName(failure) + " detail=" + std::string(detail);
}

// What the player is told when no renderer opens: each renderer tried and why it failed.
inline std::string RendererFailureText(const RendererSelection& selection) {
    std::string text = "The launcher could not start its window renderer.";
    if (!selection.skipped.empty()) {
        text += "\n" + selection.skipped + ": skipped, an earlier start stopped while opening it";
    }
    for (const RendererAttempt& attempt : selection.attempts) {
        if (attempt.failure) {
            text += "\n" + AttemptLabel(attempt.name) + ": " + attempt.failure->reason;
        }
    }
    return text;
}

} // namespace dcp
