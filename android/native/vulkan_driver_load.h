// SPDX-License-Identifier: GPL-2.0-or-later
// The order in which a bundled driver package is loaded: the Turnip rendering mode in TU_DEBUG first, then the library,
// then its identity. Written against an Environment and callbacks so desktop tests drive the same code with simulated
// dependencies.
#pragma once

#include <optional>
#include <string>

#include "vulkan_driver_policy.h"

namespace DcpVulkanDriver {

/// The process environment and the system properties Turnip falls back to.
class Environment {
public:
    virtual ~Environment() = default;
    virtual std::optional<std::string> Get(const char* name) = 0;
    virtual bool Set(const char* name, const std::string& value) = 0;
    virtual void Unset(const char* name) = 0;
    virtual std::string Property(const char* name) = 0;
};

/// Turnip reads TU_DEBUG once, at the process's first instance, and only falls back to these system properties when
/// the variable is unset: it is set before the library opens and taken back unless the library stays loaded.
class TurnipDebugFlags {
public:
    TurnipDebugFlags(Environment& env, const std::string& mode) : env_(env) {
        if (mode.empty()) return;
        const std::optional<std::string> current = env_.Get("TU_DEBUG");
        had_ = current.has_value();
        previous_ = current.value_or(std::string());
        std::string flags = previous_;
        for (const char* name : {"debug.mesa.tu.debug", "vendor.mesa.tu.debug", "mesa.tu.debug"}) {
            if (had_ || !flags.empty()) break;
            flags = env_.Property(name);
        }
        value_ = MergeTuDebug(flags, mode);
        applied_ = env_.Set("TU_DEBUG", value_);
    }
    TurnipDebugFlags(const TurnipDebugFlags&) = delete;
    TurnipDebugFlags& operator=(const TurnipDebugFlags&) = delete;
    ~TurnipDebugFlags() {
        if (!applied_ || kept_) return;
        if (had_) env_.Set("TU_DEBUG", previous_);
        else env_.Unset("TU_DEBUG");
    }
    void Keep() { kept_ = true; }
    bool Applied() const { return applied_; }
    const std::string& Value() const { return value_; }

private:
    Environment& env_;
    std::string previous_;
    std::string value_;
    bool had_ = false;
    bool applied_ = false;
    bool kept_ = false;
};

template <class Pointer>
struct LoadOutcome {
    Pointer gipa = nullptr;
    std::string error;
};

/// `announce(flags)` runs once the mode is in the environment and before the library opens; `open(error)` returns the
/// package's vkGetInstanceProcAddr or null with the reason in `error`; `verify(gipa)` returns empty when the loaded
/// library is the package. The mode stays only when the package answered.
template <class Pointer, class Announce, class Open, class Verify>
LoadOutcome<Pointer> LoadWithMemoryMode(Environment& env, const std::string& mode, Announce&& announce, Open&& open,
                                        Verify&& verify) {
    LoadOutcome<Pointer> outcome;
    TurnipDebugFlags flags(env, mode);
    announce(flags);
    Pointer gipa = open(outcome.error);
    if (!gipa) return outcome;
    outcome.error = verify(gipa);
    if (!outcome.error.empty()) return outcome;
    flags.Keep();
    outcome.gipa = gipa;
    return outcome;
}

} // namespace DcpVulkanDriver
