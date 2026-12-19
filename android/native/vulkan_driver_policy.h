// SPDX-License-Identifier: GPL-2.0-or-later
// Which Vulkan driver a process loads: the system one, or a package (bundled Turnip, bundled Turnip Legacy, a bundled
// driver the player chose by hand, or one the player imported) through libadrenotools. Pure functions over facts the
// caller gathers, so desktop tests can cover every outcome.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>

namespace DcpVulkanDriver {

enum class Request { Auto, System, Turnip, TurnipLegacy, Custom, Extra };
enum class Source { System, Bundled, Legacy, Custom, Extra };
enum class Family { Turnip, PanVK, Qualcomm, Other };

inline Request ParseRequest(std::string_view key) {
    if (key == "turnip") return Request::Turnip;
    if (key == "turnip-legacy") return Request::TurnipLegacy;
    if (key == "custom") return Request::Custom;
    if (key == "extra") return Request::Extra;
    if (key == "system" || key == "vendor") return Request::System;
    return Request::Auto;
}

inline const char* RequestKey(Request request) {
    switch (request) {
    case Request::Turnip: return "turnip";
    case Request::TurnipLegacy: return "turnip-legacy";
    case Request::Custom: return "custom";
    case Request::Extra: return "extra";
    case Request::System: return "system";
    default: return "auto";
    }
}

inline Family ParseFamily(std::string_view key) {
    if (key == "panvk") return Family::PanVK;
    if (key == "qualcomm") return Family::Qualcomm;
    if (key == "other") return Family::Other;
    return Family::Turnip;
}

inline const char* FamilyKey(Family family) {
    switch (family) {
    case Family::PanVK: return "panvk";
    case Family::Qualcomm: return "qualcomm";
    case Family::Other: return "other";
    default: return "turnip";
    }
}

inline const char* SourceKey(Source source) {
    switch (source) {
    case Source::Bundled: return "bundled";
    case Source::Legacy: return "legacy";
    case Source::Custom: return "custom";
    case Source::Extra: return "extra";
    default: return "system";
    }
}

inline constexpr std::uint32_t kQualcommVendorId = 0x5143;
inline constexpr std::uint32_t kArmVendorId = 0x13b5;
inline constexpr std::uint32_t kQualcommDriverId = 8;  // VK_DRIVER_ID_QUALCOMM_PROPRIETARY
inline constexpr std::uint32_t kTurnipDriverId = 18;   // VK_DRIVER_ID_MESA_TURNIP
inline constexpr std::uint32_t kPanVKDriverId = 20;    // VK_DRIVER_ID_MESA_PANVK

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

/// The Adreno model of a KGSL chip id the per-driver GPU lists name; 0 otherwise.
inline int AdrenoModel(std::uint32_t chip_id) {
    switch (chip_id & 0xffffff00u) {
    case 0x07010000u: return 710;
    case 0x43020000u: return 720;
    case 0x43020100u: return 722;
    case 0x44010000u: return 810;
    case 0x44010200u: return 812;
    case 0x44030000u: return 825;
    case 0x44030a00u: return 829;
    case 0x44050000u: return 830;
    case 0x44050a00u: return 840;
    default: return 0;
    }
}

inline std::string ChipText(std::uint32_t chip_id) {
    char text[16];
    std::snprintf(text, sizeof(text), "0x%08x", chip_id);
    return text;
}

inline bool KnownAdrenoModel(int model) {
    switch (model) {
    case 710: case 720: case 722: case 810: case 812: case 825: case 829: case 830: case 840: return true;
    default: return false;
    }
}

/// The Adreno model a Qualcomm Vulkan device name states ("Adreno (TM) 830", "Turnip Adreno (TM) 830"); 0 when the name
/// has no whole, known model number.
inline int AdrenoModelOfName(std::string_view name) {
    constexpr std::string_view kBrand = "ADRENO";
    std::string upper;
    for (const char c : name) upper += (c >= 'a' && c <= 'z') ? static_cast<char>(c - 'a' + 'A') : c;
    std::size_t at = 0;
    while ((at = upper.find(kBrand, at)) != std::string::npos) {
        const bool word_start = at == 0 || !((upper[at - 1] >= 'A' && upper[at - 1] <= 'Z') ||
                                             (upper[at - 1] >= '0' && upper[at - 1] <= '9'));
        std::size_t i = at + kBrand.size();
        at = i;
        if (!word_start) continue;
        while (i < upper.size() && upper[i] == ' ') ++i;
        if (upper.compare(i, 4, "(TM)") == 0) {
            i += 4;
            while (i < upper.size() && upper[i] == ' ') ++i;
        }
        std::size_t end = i;
        int model = 0;
        while (end < upper.size() && upper[end] >= '0' && upper[end] <= '9' && end - i < 4) model = model * 10 + (upper[end++] - '0');
        const bool whole = end - i == 3 && (end == upper.size() || !((upper[end] >= 'A' && upper[end] <= 'Z') ||
                                                                     (upper[end] >= '0' && upper[end] <= '9')));
        if (whole && KnownAdrenoModel(model)) return model;
    }
    return 0;
}

/// A driver package: ready to load, or `error` saying why not. `generations` (one digit per Adreno generation, "67")
/// limits a bundled package to the GPUs it was chosen for; empty means any GPU of its family.
struct Package {
    bool ready = false;
    std::string id;
    std::string name;
    std::string error;
    Family family = Family::Turnip;
    int min_api = 0;
    std::string generations;
    std::string version;
    std::string library_sha256;
    std::size_t page_size = 0; // the largest memory page its library loads on; 0 when not declared
    std::string models;        // GPU models its upstream declares ("G57 G610 G1-Ultra"); empty when none
    std::string memory_modes;      // TU_DEBUG rendering modes it accepts ("sysmem gmem"); empty when not proven
    std::string sysmem_gpus;       // Adreno models it cannot render with GMEM ("830")
    std::string experimental_gpus; // Adreno models its upstream calls experimental or unstable
    std::string auto_gpus;         // Adreno models Automatic loads it for; empty: no GPU restriction on a recommendation
};

/// The GPU as the Vulkan driver of an earlier start reported it (empty before the first start).
struct GpuModel {
    std::uint32_t vendor_id = 0;
    std::uint32_t device_id = 0;
    std::string name;
};

/// The GPU kernel devices tell the families apart: Turnip and Qualcomm drivers need Qualcomm's KGSL, PanVK needs
/// Arm's Mali kernel driver (mali_kbase) or a Panfrost/Panthor render node.
struct Facts {
    bool kgsl_device = false;
    std::uint32_t chip_id = 0;
    bool mali_device = false;
    bool drm_render_node = false;
    int api_level = 0;
    std::size_t page_size = 0;
    GpuModel gpu;
    Package bundled;
    Package legacy;
    Package custom;
    Package extra;
    bool custom_present = false;
    bool hooks_ready = false;
    std::string hooks_error;
    std::string blocked; // driver keys, one per line, that failed at an earlier start
    // Why Auto should load `extra` on this device (DriverRecommendation.java); empty: no recommendation.
    std::string recommendation;
    std::string memory_mode; // the player's GPU memory mode: "sysmem", "gmem" or empty for Automatic
};

struct Choice {
    Source source = Source::System;
    Family family = Family::Turnip;
    bool refused = false;
    bool recovery = false;
    std::string reason;
    bool Custom() const { return !refused && source != Source::System; }
};

/// The Adreno model of this device: the KGSL chip id is authoritative; only when the kernel gave none, the Vulkan name a
/// Qualcomm driver reported at an earlier start. 0 when unknown.
inline int ResolveAdrenoModel(const Facts& facts) {
    if (facts.chip_id) return AdrenoModel(facts.chip_id);
    if (!facts.kgsl_device || facts.gpu.vendor_id != kQualcommVendorId) return 0;
    return AdrenoModelOfName(facts.gpu.name);
}

/// The Adreno generation of this device (6, 7 or 8); 0 when unknown. Follows the chip id, else the identified model.
inline int AdrenoGeneration(const Facts& facts) {
    if (facts.chip_id) return ChipGeneration(facts.chip_id);
    return ResolveAdrenoModel(facts) / 100;
}

inline const Package* PackageOf(Source source, const Facts& facts) {
    switch (source) {
    case Source::Bundled: return &facts.bundled;
    case Source::Legacy: return &facts.legacy;
    case Source::Custom: return &facts.custom;
    case Source::Extra: return &facts.extra;
    default: return nullptr;
    }
}

/// Stable name of what a process loads, used by the recovery record: "system", or source:package id.
inline std::string DriverKey(Source source, const Facts& facts) {
    const Package* package = PackageOf(source, facts);
    if (!package) return "system";
    return std::string(SourceKey(source)) + ":" + package->id;
}

inline bool Blocked(const std::string& key, const Facts& facts) {
    if (key.empty() || key == "system") return false;
    std::size_t at = 0;
    while (at <= facts.blocked.size()) {
        std::size_t end = facts.blocked.find('\n', at);
        if (end == std::string::npos) end = facts.blocked.size();
        std::string_view line(facts.blocked.data() + at, end - at);
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.remove_suffix(1);
        if (line == key) return true;
        at = end + 1;
    }
    return false;
}

inline char Upper(char c) {
    return c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c;
}

inline bool Alnum(char c) {
    return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

/// The Mali model of a Vulkan or OpenGL ES device name, upper case: "Mali-G715-Immortalis MC11", "Immortalis-G715 MC11",
/// "Mali-G715 (Panfrost)" and JimVulkan's "PanVK-G715 MC11" are all "G715"; "Mali-G1-Ultra MC12" is "G1-ULTRA", "Mali-T880" is "T880". Empty when none.
inline std::string MaliModel(std::string_view name) {
    std::string upper;
    for (const char c : name) upper += Upper(c);
    for (const std::string_view brand : {"MALI-", "IMMORTALIS-", "PANVK-"}) {
        std::size_t at = 0;
        while ((at = upper.find(brand, at)) != std::string::npos) {
            std::size_t i = at + brand.size();
            at = i;
            if (i + 1 >= upper.size() || (upper[i] != 'G' && upper[i] != 'T')) continue;
            std::string model(1, upper[i++]);
            while (i < upper.size() && upper[i] >= '0' && upper[i] <= '9') model += upper[i++];
            if (model.size() < 2) continue;
            if (model == "G1" && i < upper.size() && upper[i] == '-') {
                std::size_t end = i + 1;
                while (end < upper.size() && Alnum(upper[end])) ++end;
                const std::string tier = upper.substr(i, end - i);
                if (tier == "-ULTRA" || tier == "-PREMIUM" || tier == "-PRO") model += tier;
            }
            return model;
        }
    }
    return {};
}

/// Whether `models` (space or comma separated, any case) names `model`.
inline bool DeclaresModel(std::string_view models, std::string_view model) {
    if (model.empty()) return false;
    std::size_t at = 0;
    while (at < models.size()) {
        while (at < models.size() && (models[at] == ' ' || models[at] == ',')) ++at;
        std::size_t end = at;
        while (end < models.size() && models[end] != ' ' && models[end] != ',') ++end;
        std::string token;
        for (std::size_t i = at; i < end; ++i) token += Upper(models[i]);
        if (token.rfind("IMMORTALIS-", 0) == 0) token.erase(0, 11);
        if (token.rfind("MALI-", 0) == 0) token.erase(0, 5);
        if (!token.empty() && token == model) return true;
        at = end;
    }
    return false;
}

/// The Mali model of this device, from the Vulkan vendor id and device name of an earlier start; empty when unknown.
inline std::string DeviceMaliModel(const Facts& facts) {
    if (facts.gpu.vendor_id != 0 && facts.gpu.vendor_id != kArmVendorId) return {};
    return MaliModel(facts.gpu.name);
}

enum class Fit { Declared, Unknown, Incompatible };

struct ModelVerdict {
    Fit fit = Fit::Unknown;
    std::string why;
};

/// How a package's declared GPUs match this GPU. Only Declared is a model its upstream lists; Unknown is shown as such
/// and stays an experimental choice; Incompatible is a GPU the driver cannot run on.
inline ModelVerdict ModelFit(const Package& package, const Facts& facts) {
    switch (package.family) {
    case Family::Turnip:
    case Family::Qualcomm: {
        const int generation = AdrenoGeneration(facts);
        if (!generation) return {Fit::Unknown, "the Adreno model is not identified (chip id " + ChipText(facts.chip_id) + ")"};
        const std::string adreno = "Adreno " + std::to_string(generation) + "xx";
        if (package.generations.empty()) return {Fit::Unknown, "the package declares no Adreno generations"};
        if (package.generations.find(static_cast<char>('0' + generation)) == std::string::npos) {
            return {Fit::Incompatible, "not enabled for " + adreno + " (chip id " + ChipText(facts.chip_id) + ")"};
        }
        const int model = AdrenoModel(facts.chip_id);
        if (model && DeclaresModel(package.experimental_gpus, std::to_string(model))) {
            return {Fit::Unknown, "Adreno " + std::to_string(model) + " is experimental or unstable in this driver"};
        }
        return {Fit::Declared, adreno + " is a declared GPU"};
    }
    case Family::PanVK: {
        const std::string model = DeviceMaliModel(facts);
        if (!model.empty() && model[0] == 'T') {
            return {Fit::Incompatible, "Mali-" + model + " is a Midgard GPU; PanVK runs on Bifrost and newer Mali GPUs"};
        }
        if (model.empty()) return {Fit::Unknown, "the Mali model is not known yet (it is read at the first game start)"};
        if (package.models.empty()) return {Fit::Unknown, "the package declares no Mali models"};
        if (!DeclaresModel(package.models, model)) {
            return {Fit::Unknown, "Mali-" + model + " is not among the GPUs it declares (" + package.models + ")"};
        }
        return {Fit::Declared, "Mali-" + model + " is a declared GPU"};
    }
    case Family::Other: return {Fit::Unknown, "an imported driver of another family declares no GPUs"};
    }
    return {};
}

/// Why `package` cannot run on this device; empty when it can. The same rules decide what the launcher lists as
/// compatible and what a process agrees to load.
inline std::string GpuIncompatibility(const Package& package, const Facts& facts) {
    switch (package.family) {
    case Family::Turnip:
    case Family::Qualcomm:
        if (!facts.kgsl_device) return "runs only on Qualcomm Adreno GPUs (no KGSL device /dev/kgsl-3d0)";
        if (!package.generations.empty()) {
            const int generation = AdrenoGeneration(facts);
            if (!generation || package.generations.find(static_cast<char>('0' + generation)) == std::string::npos) {
                return "not enabled for this Adreno GPU (chip id " + ChipText(facts.chip_id) + ")";
            }
        }
        return {};
    case Family::PanVK:
        if (facts.kgsl_device) return "runs only on Arm Mali GPUs; this device has a Qualcomm Adreno GPU";
        if (!facts.mali_device && !facts.drm_render_node) {
            return "no Arm Mali GPU device (/dev/mali0) or Panfrost render node (/dev/dri/renderD128)";
        }
        if (const ModelVerdict verdict = ModelFit(package, facts); verdict.fit == Fit::Incompatible) return verdict.why;
        return {};
    case Family::Other: return {};
    }
    return {};
}

inline std::string Incompatibility(const Package& package, const Facts& facts) {
    std::string why = GpuIncompatibility(package, facts);
    if (why.empty() && package.min_api > 0 && facts.api_level > 0 && package.min_api > facts.api_level) {
        why = "needs Android API " + std::to_string(package.min_api) + "; this device has API " +
              std::to_string(facts.api_level);
    }
    if (why.empty() && package.page_size > 0 && facts.page_size > package.page_size) {
        why = "supports only " + std::to_string(package.page_size / 1024) + " KiB memory pages; this device uses " +
              std::to_string(facts.page_size / 1024) + " KiB";
    }
    return why;
}

inline std::string DisplayName(Source source, const Package& package) {
    if (!package.name.empty()) return package.name;
    switch (source) {
    case Source::Bundled: return "Turnip";
    case Source::Legacy: return "Turnip Legacy";
    case Source::Extra: return "the chosen bundled driver";
    default: return "the imported driver";
    }
}

/// Empty when `source` can be loaded, else why not.
inline std::string Blocker(Source source, const Facts& facts) {
    const Package* package = PackageOf(source, facts);
    if (!package) return {};
    if (source == Source::Custom && !facts.custom_present) return "no imported driver is selected";
    const std::string why = Incompatibility(*package, facts);
    if (!why.empty()) return DisplayName(source, *package) + " " + why;
    if (!package->ready) {
        if (!package->error.empty()) return package->error;
        if (source == Source::Extra) return "this build does not bundle the chosen driver";
        return source == Source::Legacy ? "this build bundles no Turnip Legacy driver"
                                        : "this build bundles no Turnip driver";
    }
    if (!facts.hooks_ready) {
        return facts.hooks_error.empty() ? "libadrenotools hook libraries unavailable" : facts.hooks_error;
    }
    return {};
}

inline std::string Label(Source source, const Facts& facts) {
    const Package* package = PackageOf(source, facts);
    if (!package) return "the system driver";
    const char* what = source == Source::Bundled  ? "bundled package "
                       : source == Source::Legacy ? "bundled legacy package "
                       : source == Source::Extra  ? "bundled package "
                                                  : "imported package ";
    return what + package->name;
}

/// Whether a recommended package may be loaded on this GPU: one that names Adreno models in `auto_gpus` only on those.
inline std::string AutoGpuMismatch(const Package& package, const Facts& facts) {
    if (package.auto_gpus.empty()) return {};
    const int model = ResolveAdrenoModel(facts);
    if (model && DeclaresModel(package.auto_gpus, std::to_string(model))) return {};
    return DisplayName(Source::Extra, package) + " is recommended only for Adreno " + package.auto_gpus +
           (model ? "; this GPU is Adreno " + std::to_string(model) : "; this GPU is not identified");
}

/// Auto: the bundled driver recommended for this exact device, then bundled Turnip on the Adreno GPUs it is enabled for,
/// then bundled Turnip Legacy, then the system driver. It never loads an imported package or another bundled one meant
/// for a choice by hand, and skips a driver that failed at an earlier start.
inline Choice ChooseAuto(const Facts& facts, std::string notes) {
    Choice choice;
    const bool offered = !facts.recommendation.empty() || !facts.extra.auto_gpus.empty();
    if (offered) {
        std::string blocker = AutoGpuMismatch(facts.extra, facts);
        if (blocker.empty()) {
            blocker = Blocked(DriverKey(Source::Extra, facts), facts) ? Label(Source::Extra, facts) + " failed at an earlier start"
                                                                       : Blocker(Source::Extra, facts);
        }
        if (blocker.empty()) {
            choice.source = Source::Extra;
            choice.family = facts.extra.family;
            choice.reason = "Auto: " + Label(Source::Extra, facts) + " (recommended for this device: " +
                            (facts.recommendation.empty() ? "Adreno " + std::to_string(ResolveAdrenoModel(facts))
                                                          : facts.recommendation) +
                            ")";
            return choice;
        }
        notes = "recommended driver not used: " + blocker;
    }
    for (const Source source : {Source::Bundled, Source::Legacy}) {
        const Package* package = PackageOf(source, facts);
        if (source == Source::Legacy && !package->ready && package->error.empty()) continue;
        std::string blocker = Blocked(DriverKey(source, facts), facts)
                                  ? Label(source, facts) + " failed at an earlier start"
                                  : Blocker(source, facts);
        if (blocker.empty()) {
            choice.source = source;
            choice.family = package->family;
            choice.reason = "Auto: " + Label(source, facts) + (notes.empty() ? "" : " (" + notes + ")");
            return choice;
        }
        if (source == Source::Bundled || facts.kgsl_device) notes += (notes.empty() ? "" : "; ") + blocker;
    }
    choice.reason = "system driver (" + (notes.empty() ? std::string("Auto") : notes) + ")";
    return choice;
}

inline Choice Choose(Request request, const Facts& facts) {
    if (request == Request::System) {
        Choice choice;
        choice.reason = "system driver selected";
        return choice;
    }
    if (request == Request::Auto) return ChooseAuto(facts, {});
    const Source target = request == Request::Turnip         ? Source::Bundled
                          : request == Request::TurnipLegacy ? Source::Legacy
                          : request == Request::Extra        ? Source::Extra
                                                             : Source::Custom;
    const std::string key = DriverKey(target, facts);
    if (Blocked(key, facts)) {
        Choice choice = ChooseAuto(facts, {});
        choice.recovery = true;
        choice.reason = "recovery: " + Label(target, facts) + " failed at an earlier start; this start uses " +
                        (choice.Custom() ? Label(choice.source, facts) : std::string("the system driver")) +
                        " until the driver is retried or another one is chosen";
        return choice;
    }
    Choice choice;
    const std::string blocker = Blocker(target, facts);
    if (!blocker.empty()) {
        choice.refused = true;
        choice.reason = std::string(RequestKey(request)) + " driver requested but unavailable: " + blocker;
        return choice;
    }
    choice.source = target;
    choice.family = PackageOf(target, facts)->family;
    choice.reason = std::string(RequestKey(request)) + " selected: " + Label(target, facts);
    return choice;
}

struct MemoryPlan {
    std::string mode; // "sysmem" or "gmem" to request from the driver; empty leaves its own choice
    std::string why;
};

/// The Turnip rendering mode to request before the chosen package is loaded. The player's choice belongs to the
/// driver it was made for, never to a recovery or fallback; a GPU that needs SYSMEM gets it whatever was asked.
inline MemoryPlan PlanMemory(Request request, const Choice& choice, const Facts& facts) {
    const Package* package = choice.Custom() ? PackageOf(choice.source, facts) : nullptr;
    if (!package || package->family != Family::Turnip || package->memory_modes.empty()) return {};
    const bool chosen = !choice.recovery && ((request == Request::Turnip && choice.source == Source::Bundled) ||
                                             (request == Request::TurnipLegacy && choice.source == Source::Legacy) ||
                                             (request == Request::Extra && choice.source == Source::Extra));
    const std::string asked =
        chosen && package->memory_modes.find(facts.memory_mode) != std::string::npos ? facts.memory_mode : std::string();
    const int model = ResolveAdrenoModel(facts);
    const bool needs_sysmem = model && DeclaresModel(package->sysmem_gpus, std::to_string(model));
    if (needs_sysmem) {
        const std::string adreno = "Adreno " + std::to_string(model);
        if (asked == "gmem") return {"sysmem", "GMEM is not supported on " + adreno + " by this driver"};
        if (asked == "sysmem") return {"sysmem", "selected by the player"};
        return {"sysmem", "Automatic: " + adreno + " needs SYSMEM with this driver"};
    }
    if (asked == "sysmem" || asked == "gmem") return {asked, "selected by the player"};
    return {"", "Automatic: the driver chooses"};
}

/// TU_DEBUG with the rendering mode replaced; every other flag already there stays.
inline std::string MergeTuDebug(std::string_view existing, std::string_view mode) {
    if (mode.empty()) return std::string(existing);
    std::string out;
    std::size_t at = 0;
    while (at < existing.size()) {
        const std::size_t end = std::min(existing.find_first_of(", \n", at), existing.size());
        const std::string_view flag = existing.substr(at, end - at);
        if (!flag.empty() && flag != "sysmem" && flag != "gmem") {
            out += flag;
            out += ',';
        }
        at = end + 1;
    }
    out += mode;
    return out;
}

/// What answered after a package load. libadrenotools loads the vendor driver without an error when the custom one
/// cannot be opened, so a known family must report its own driver id, and any package must be mapped in the process
/// (`mapped`). Empty when the package answered.
inline std::string LoadedDriverError(Family family, bool enumerated, std::uint32_t devices, std::uint32_t driver_id,
                                     bool mapped) {
    if (!enumerated || !devices) return "the loaded driver reports no Vulkan device (this GPU is not supported by it)";
    const std::uint32_t expected = family == Family::Turnip    ? kTurnipDriverId
                                   : family == Family::PanVK    ? kPanVKDriverId
                                   : family == Family::Qualcomm ? kQualcommDriverId
                                                                : 0;
    if (expected && driver_id != expected) {
        return "another driver answered (driver id " + std::to_string(driver_id) + ", expected " +
               std::to_string(expected) + "): the package failed to load";
    }
    if (!mapped) return "the package's library is not loaded in this process: the system driver answered instead";
    return {};
}

/// True when a line of /proc/self/maps names `path`.
inline bool MapsName(std::string_view maps, std::string_view path) {
    if (path.empty()) return false;
    std::size_t at = 0;
    while ((at = maps.find(path, at)) != std::string_view::npos) {
        const std::size_t end = at + path.size();
        if (end == maps.size() || maps[end] == '\n' || maps[end] == ' ') return true;
        at = end;
    }
    return false;
}

inline const char* Compatibility(const Facts& facts) {
    if (facts.kgsl_device) {
        if (facts.bundled.ready && Incompatibility(facts.bundled, facts).empty()) {
            return "Adreno with bundled Turnip (not validated on this game)";
        }
        return "Adreno without bundled Turnip: system or imported driver";
    }
    if (facts.mali_device) return "experimental (Arm Mali: system driver, or a bundled or imported PanVK by choice)";
    return "experimental (not an Adreno or Mali GPU)";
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

/// A package id: the directory name the store gives it ([A-Za-z0-9_-]).
inline bool SafePackageId(std::string_view id) {
    if (id.empty() || id.size() > 96) return false;
    for (const char c : id) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
                        c == '-';
        if (!ok) return false;
    }
    return true;
}

} // namespace DcpVulkanDriver
