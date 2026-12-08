// SPDX-License-Identifier: GPL-2.0-or-later
// Which Vulkan driver a process loads: the system one, or Turnip (bundled or imported) through libadrenotools.
// Pure functions over facts the caller gathers, so desktop tests can cover every outcome.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>

namespace DcpVulkanDriver {

enum class Request { Auto, Turnip, System };
enum class Source { System, Bundled, Imported };

inline Request ParseRequest(std::string_view key) {
    if (key == "turnip") return Request::Turnip;
    if (key == "system" || key == "vendor") return Request::System;
    return Request::Auto;
}

inline const char* RequestKey(Request request) {
    switch (request) {
    case Request::Turnip: return "turnip";
    case Request::System: return "system";
    default: return "auto";
    }
}

inline constexpr std::uint32_t kQualcommVendorId = 0x5143;
inline constexpr std::uint32_t kTurnipDriverId = 18; // VK_DRIVER_ID_MESA_TURNIP

/// Adreno generation of a KGSL chip id (core:8 major:8 minor:8 patch:8); 0 when unknown.
inline int ChipGeneration(std::uint32_t chip_id) {
    const unsigned core = chip_id >> 24;
    const unsigned major = (chip_id >> 16) & 0xff;
    if (core == 6) return 6;
    if (core == 7) return major ? 7 : 0; // 0x0700xxxx is the A702 family: no BC textures or tessellation
    if (core == 0x43) return 7;
    if (core == 0x44) return 8;
    return 0;
}

inline std::string ChipText(std::uint32_t chip_id) {
    char text[16];
    std::snprintf(text, sizeof(text), "0x%08x", chip_id);
    return text;
}

struct Package {
    bool ready = false;
    std::string name;
    std::string error;
};

/// Turnip on Android needs the Qualcomm KGSL kernel device; it never runs on Mali or other GPUs.
struct Facts {
    bool kgsl_device = false;
    std::uint32_t chip_id = 0;
    Package bundled;
    std::string bundled_generations; // one digit per Adreno generation the bundled package is enabled for
    Package imported;
    bool imported_present = false;
    bool hooks_ready = false;
    std::string hooks_error;
};

struct Choice {
    Source source = Source::System;
    bool refused = false;
    std::string reason;
    bool Turnip() const { return !refused && source != Source::System; }
};

inline bool BundledCovers(const Facts& facts) {
    const int generation = ChipGeneration(facts.chip_id);
    return generation && facts.bundled_generations.find(static_cast<char>('0' + generation)) != std::string::npos;
}

/// Auto uses only the bundled package; an imported one is used when Turnip is selected explicitly.
inline Choice Choose(Request request, const Facts& facts) {
    Choice choice;
    if (request == Request::System) {
        choice.reason = "system driver selected";
        return choice;
    }
    const bool imported = request == Request::Turnip && facts.imported_present;
    std::string blocker;
    if (!facts.kgsl_device) {
        blocker = "no Qualcomm KGSL GPU device (/dev/kgsl-3d0): Turnip runs only on Adreno";
    } else if (!facts.hooks_ready) {
        blocker = facts.hooks_error.empty() ? "libadrenotools hook libraries unavailable" : facts.hooks_error;
    } else if (imported) {
        if (!facts.imported.ready) blocker = facts.imported.error;
    } else if (!facts.bundled.ready) {
        blocker = facts.bundled.error.empty() ? "this build bundles no Turnip driver" : facts.bundled.error;
    } else if (!BundledCovers(facts)) {
        blocker = "the bundled Turnip driver is not enabled for this GPU (chip id " + ChipText(facts.chip_id) + ")";
    }
    if (blocker.empty()) {
        choice.source = imported ? Source::Imported : Source::Bundled;
        choice.reason = std::string(request == Request::Turnip ? "Turnip selected" : "Auto") + ": " +
                        (imported ? "imported package " + facts.imported.name
                                  : "bundled package " + facts.bundled.name);
        return choice;
    }
    if (request == Request::Turnip) {
        choice.refused = true;
        choice.reason = "Turnip requested but unavailable: " + blocker;
        return choice;
    }
    choice.reason = "system driver (" + blocker + ")";
    return choice;
}

/// What answered after a Turnip load. libadrenotools loads the vendor driver without an error when the custom one
/// cannot be opened, so only the driver id proves Turnip is active. Empty when it is.
inline std::string LoadedDriverError(bool enumerated, std::uint32_t devices, std::uint32_t driver_id) {
    if (!enumerated || !devices) return "the loaded driver reports no Vulkan device (this GPU is not supported by it)";
    if (driver_id != kTurnipDriverId) {
        return "the vendor driver answered instead of Turnip (the package failed to load; driver id " +
               std::to_string(driver_id) + ")";
    }
    return {};
}

inline const char* Compatibility(const Facts& facts) {
    if (!facts.kgsl_device) return "experimental (not an Adreno GPU)";
    if (facts.bundled.ready && BundledCovers(facts)) return "Adreno with bundled Turnip (not validated on this game)";
    return "Adreno without bundled Turnip: system or imported driver";
}

/// An ELF64 little-endian AArch64 shared object; empty when it is one, else why not.
inline std::string CheckElf(const unsigned char* header, std::size_t size) {
    if (size < 64) return "not an ELF file (too short)";
    if (header[0] != 0x7f || header[1] != 'E' || header[2] != 'L' || header[3] != 'F') return "not an ELF file";
    if (header[4] != 2) return "not a 64-bit ELF file";
    if (header[5] != 1) return "not a little-endian ELF file";
    const unsigned type = header[16] | (header[17] << 8);
    const unsigned machine = header[18] | (header[19] << 8);
    if (machine != 183) return "not an AArch64 library (ELF machine " + std::to_string(machine) + ")";
    if (type != 3) return "not a shared library (ELF type " + std::to_string(type) + ")";
    return {};
}

/// A library name a package may declare: a plain *.so file name (community packages also use vulkan.*.so).
inline bool SafeLibraryName(std::string_view name) {
    if (name.size() < 4 || name.size() > 128 || name.front() == '.') return false;
    if (name.substr(name.size() - 3) != ".so") return false;
    for (const char c : name) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
                        c == '-' || c == '.';
        if (!ok) return false;
    }
    return name.find("..") == std::string_view::npos;
}

} // namespace DcpVulkanDriver
