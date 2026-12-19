#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "vulkan_driver_policy.h"

namespace dcp::android_driver {

// One driver the app can load (VulkanDriverStore / DriverCatalog.java): the bundled Turnip and Turnip Legacy that
// Automatic uses, a bundled driver only the player chooses ("extra"), or a package the player imported. A bundled
// driver is extracted when a start needs it, so `installed` false with no error still means available.
struct Entry {
    std::string kind; // "bundled", "legacy", "extra" or "package"
    bool installed = false;
    bool experimental = false;
    std::string id, stable_id, name, version, vendor, family = "turnip", library, description, author, sha, error,
        generations, gpus, models, memory_modes, sysmem_gpus, experimental_gpus, suggest_gpus;
    int min_api = 0;
    int page_size = 0;

    bool Imported() const { return kind == "package"; }
    bool Extra() const { return kind == "extra"; }
    // The recovery record's key (DriverKey in vulkan_driver_policy.h).
    std::string Key() const { return (Imported() ? std::string("custom") : kind) + ":" + id; }
    // Name and version, each once; bundled names already carry theirs.
    std::string Label() const {
        return version.empty() || name.find(version) != std::string::npos ? name : name + " " + version;
    }
    // The selection request that loads it, and the id that request names.
    const char* Request() const {
        return Imported() ? "custom" : Extra() ? "extra" : kind == "legacy" ? "turnip-legacy" : "turnip";
    }
    std::string RequestId() const { return Imported() ? id : Extra() ? stable_id : std::string(); }
};

struct Failure {
    std::string key, reason;
};

struct Rating {
    std::string key, verdict; // verdict "good" or "bad": the player's word on the picture, never a first frame
};

struct Catalog {
    bool known = false;
    // last_presented: the last driver that presented a frame, which proves it starts, not that it draws correctly.
    std::string request = "auto", selected_id, soc, last_presented, last_presented_name;
    DcpVulkanDriver::GpuModel gpu; // the Vulkan identity the last game start kept; empty before one
    std::vector<Entry> drivers;
    std::vector<Failure> failures;
    std::vector<Rating> ratings;
    std::string recommended_id, recommended_why; // the bundled driver Automatic prefers on this exact device
    std::string imported_id; // the package the answered import added
    std::string memory_mode; // the player's "sysmem" or "gmem" for the selected driver; empty for Automatic

    std::string RatingOf(std::string_view key) const {
        for (const Rating& rating : ratings) {
            if (rating.key == key) return rating.verdict;
        }
        return {};
    }

    const Failure* FailureOf(std::string_view key) const {
        for (const Failure& failure : failures) {
            if (failure.key == key) return &failure;
        }
        return nullptr;
    }
    const Entry* Selected() const {
        for (const Entry& entry : drivers) {
            if (request != entry.Request()) continue;
            if (entry.RequestId().empty() || entry.RequestId() == selected_id) return &entry;
        }
        return nullptr;
    }
};

inline std::vector<std::string_view> Fields(std::string_view line) {
    std::vector<std::string_view> out;
    size_t at = 0;
    while (true) {
        const size_t tab = line.find('\t', at);
        out.push_back(line.substr(at, tab == std::string_view::npos ? std::string_view::npos : tab - at));
        if (tab == std::string_view::npos) return out;
        at = tab + 1;
    }
}

inline std::uint32_t HexNumber(std::string_view text) {
    if (text.size() > 2 && text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) text.remove_prefix(2);
    std::uint32_t value = 0;
    for (const char c : text) {
        const int digit = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (digit < 0 || value > 0x0fffffffu) return 0;
        value = value * 16 + static_cast<std::uint32_t>(digit);
    }
    return value;
}

inline int Number(std::string_view text) {
    int value = 0;
    for (const char c : text) {
        if (c < '0' || c > '9' || value > 100000) return 0;
        value = value * 10 + (c - '0');
    }
    return value;
}

inline Catalog Parse(std::string_view text) {
    Catalog catalog;
    size_t at = 0;
    while (at < text.size()) {
        size_t end = text.find('\n', at);
        if (end == std::string_view::npos) end = text.size();
        std::string_view line = text.substr(at, end - at);
        at = end + 1;
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        const std::vector<std::string_view> f = Fields(line);
        const auto get = [&f](size_t i) { return i < f.size() ? std::string(f[i]) : std::string(); };
        if (f[0] == "selected" && f.size() >= 2) {
            catalog.known = true;
            catalog.request = get(1);
            catalog.selected_id = get(2);
        } else if (f[0] == "memory") {
            catalog.memory_mode = get(1);
        } else if (f[0] == "traits" && f.size() >= 7) {
            for (Entry& entry : catalog.drivers) {
                if (entry.Imported() || entry.stable_id != f[1]) continue;
                entry.memory_modes = get(2);
                entry.sysmem_gpus = get(3);
                entry.experimental_gpus = get(4);
                entry.suggest_gpus = get(5);
                entry.author = get(6);
            }
        } else if (f[0] == "soc") {
            catalog.soc = get(1);
        } else if (f[0] == "gpu" && f.size() >= 4) {
            catalog.gpu.vendor_id = HexNumber(f[1]);
            catalog.gpu.device_id = HexNumber(f[2]);
            catalog.gpu.name = get(3);
        } else if ((f[0] == "bundled" || f[0] == "legacy" || f[0] == "extra") && f.size() >= 9) {
            Entry entry;
            entry.kind = get(0);
            entry.installed = f[1] == "1";
            entry.id = get(2);
            entry.name = get(3);
            entry.version = get(4);
            entry.min_api = Number(f[5]);
            entry.generations = get(6);
            entry.sha = get(7);
            entry.error = get(8);
            entry.stable_id = get(9);
            if (f.size() > 10 && !f[10].empty()) entry.family = get(10);
            entry.experimental = get(11) == "1";
            entry.gpus = get(12);
            entry.models = get(13);
            entry.page_size = Number(f.size() > 14 ? f[14] : std::string_view());
            entry.vendor = "Mesa";
            if (entry.Extra() && entry.stable_id.empty()) continue;
            catalog.drivers.push_back(std::move(entry));
        } else if (f[0] == "package" && f.size() >= 11) {
            Entry entry;
            entry.kind = "package";
            entry.installed = true;
            entry.id = get(1);
            entry.name = get(2);
            entry.version = get(3);
            entry.vendor = get(4);
            entry.family = get(5);
            entry.min_api = Number(f[6]);
            entry.sha = get(7);
            entry.library = get(8);
            entry.description = get(9);
            entry.error = get(10);
            entry.author = get(11);
            catalog.drivers.push_back(std::move(entry));
        } else if (f[0] == "last_presented" || f[0] == "last_good") {
            catalog.last_presented = get(1);
            catalog.last_presented_name = get(2);
        } else if (f[0] == "failed" && f.size() >= 3) {
            catalog.failures.push_back({get(1), get(2)});
        } else if (f[0] == "rated" && f.size() >= 3 && (f[2] == "good" || f[2] == "bad")) {
            catalog.ratings.push_back({get(1), get(2)});
        } else if (f[0] == "recommended" && f.size() >= 2) {
            catalog.recommended_id = get(1);
            catalog.recommended_why = get(2);
        } else if (f[0] == "imported") {
            catalog.imported_id = get(1);
        }
    }
    return catalog;
}

// The device as vulkan_driver.cpp gathers it; the launcher process reads the same facts as the game's.
struct Device {
    int api_level = 0;
    bool kgsl = false;
    std::uint32_t chip_id = 0;
    bool mali = false;
    bool drm_render_node = false;
    int page_size = 0;
    DcpVulkanDriver::GpuModel gpu;
};

inline DcpVulkanDriver::Package PackageOf(const Entry& entry) {
    DcpVulkanDriver::Package package;
    package.family = DcpVulkanDriver::ParseFamily(entry.family);
    package.min_api = entry.min_api;
    package.generations = entry.generations;
    package.models = entry.models;
    package.page_size = entry.page_size > 0 ? static_cast<std::size_t>(entry.page_size) : 0;
    package.name = entry.name;
    package.memory_modes = entry.memory_modes;
    package.sysmem_gpus = entry.sysmem_gpus;
    package.experimental_gpus = entry.experimental_gpus;
    return package;
}

inline DcpVulkanDriver::Facts FactsOf(const Device& device) {
    DcpVulkanDriver::Facts facts;
    facts.api_level = device.api_level;
    facts.kgsl_device = device.kgsl;
    facts.chip_id = device.chip_id;
    facts.mali_device = device.mali;
    facts.drm_render_node = device.drm_render_node;
    facts.page_size = device.page_size > 0 ? static_cast<std::size_t>(device.page_size) : 0;
    facts.gpu = device.gpu;
    return facts;
}

// Whether `entry`'s upstream declares this GPU; Unknown says why it is not known to run here.
inline DcpVulkanDriver::ModelVerdict Fit(const Entry& entry, const Device& device) {
    return DcpVulkanDriver::ModelFit(PackageOf(entry), FactsOf(device));
}

// Why `entry` cannot run on this device; empty when it can. The same rule the game process applies before loading it.
inline std::string Incompatibility(const Entry& entry, const Device& device) {
    std::string why = DcpVulkanDriver::Incompatibility(PackageOf(entry), FactsOf(device));
    if (why.empty() && !entry.error.empty()) why = entry.error;
    if (why.empty() && entry.Imported() && !entry.installed) why = "not installed";
    return why;
}

// Whether the launcher lists `entry` on this device at all: a driver for another GPU family is left out, one for this
// family that cannot run here is listed with the reason. Imported packages are always listed, so they can be removed.
inline bool Relevant(const Entry& entry, const Device& device) {
    if (entry.Imported()) return true;
    const DcpVulkanDriver::Family family = DcpVulkanDriver::ParseFamily(entry.family);
    if (family == DcpVulkanDriver::Family::PanVK) return !device.kgsl && (device.mali || device.drm_render_node);
    if (family == DcpVulkanDriver::Family::Other) return true;
    return device.kgsl;
}

// Whether an Adreno model list of a descriptor ("710 830") names this GPU.
inline bool NamesGpu(const std::string& list, const Device& device) {
    const int model = DcpVulkanDriver::ResolveAdrenoModel(FactsOf(device));
    return model != 0 && DcpVulkanDriver::DeclaresModel(list, std::to_string(model));
}

// A bundled driver suggested for this GPU. Automatic loads it only where the driver's descriptor names the GPU for it.
inline bool Suggested(const Entry& entry, const Device& device) {
    return !entry.Imported() && NamesGpu(entry.suggest_gpus, device) && Incompatibility(entry, device).empty();
}

// The selected bundled driver when its GPU memory mode can be chosen here, else null.
inline const Entry* MemoryEntry(const Catalog& catalog, const Device& device) {
    const Entry* entry = catalog.Selected();
    if (!entry || entry->Imported() || entry->memory_modes.empty() || entry->family != "turnip") return nullptr;
    return Incompatibility(*entry, device).empty() ? entry : nullptr;
}

// key=value lines of dcp_vulkan_driver_identity: the driver the next game start loads.
struct Next {
    std::string key, family, name, reason, memory_mode;
    bool recovery = false;
};

inline Next ParseNext(std::string_view text) {
    Next next;
    size_t at = 0;
    while (at < text.size()) {
        size_t end = text.find('\n', at);
        if (end == std::string_view::npos) end = text.size();
        const std::string_view line = text.substr(at, end - at);
        at = end + 1;
        const size_t eq = line.find('=');
        if (eq == std::string_view::npos) continue;
        const std::string_view key = line.substr(0, eq);
        const std::string value(line.substr(eq + 1));
        if (key == "driver_key") next.key = value;
        else if (key == "driver_family") next.family = value;
        else if (key == "driver_name") next.name = value;
        else if (key == "driver_reason") next.reason = value;
        else if (key == "driver_memory_mode") next.memory_mode = value;
        else if (key == "driver_recovery") next.recovery = value == "1";
    }
    return next;
}

// What the player chose, in words; Automatic and System need no package.
inline std::string ChoiceName(const Catalog& catalog) {
    if (catalog.request == "system") return "System Driver";
    if (catalog.request == "auto" || catalog.request.empty()) return "Automatic (Recommended)";
    const Entry* entry = catalog.Selected();
    if (entry) return entry->Label();
    if (catalog.request == "turnip-legacy") return "Turnip Legacy (Mesa)";
    if (catalog.request == "extra") return "Bundled driver";
    return catalog.request == "turnip" ? "Turnip (Mesa)" : "Imported driver";
}

// The driver Automatic loads at the next start; empty for another choice or before the policy answered.
inline std::string PredictedDriver(const Catalog& catalog, const Next& next) {
    if (catalog.request != "auto" || next.name.empty()) return {};
    return next.family == "system" ? "System Driver" : next.name;
}

// Whether Automatic loads this bundled driver at the next start (not a recovery start).
inline bool AutoUses(const Catalog& catalog, const Next& next, const Entry& entry) {
    return catalog.request == "auto" && !next.recovery && !entry.Imported() && !entry.id.empty() && next.key == entry.Key();
}

// The TU_DEBUG rendering mode the next start asks of the driver Automatic loads ("SYSMEM (System Memory)"); empty when none.
inline const char* PredictedMemory(const Catalog& catalog, const Next& next) {
    if (catalog.request != "auto" || next.recovery || next.family != "turnip") return "";
    return next.memory_mode == "sysmem" ? "SYSMEM (System Memory)" : next.memory_mode == "gmem" ? "GMEM (GPU Internal Memory)" : "";
}

// Why the next start does not load what the player chose: a safe driver after a failure, or a choice that cannot load.
enum class Deviation { kNone, kRecovery, kCannotLoad };

inline Deviation DeviationOf(const Catalog& catalog, const Next& next) {
    if (next.recovery) return Deviation::kRecovery;
    const bool package = catalog.request != "auto" && catalog.request != "system" && !catalog.request.empty();
    return package && next.family == "system" ? Deviation::kCannotLoad : Deviation::kNone;
}

// The phone's GPU as its own OpenGL ES driver names it, which a chosen Vulkan driver cannot rename.
inline std::string PhysicalGpu(std::string_view gl_renderer, const Device& device) {
    if (!gl_renderer.empty()) return std::string(gl_renderer);
    if (!device.gpu.name.empty()) return device.gpu.name;
    return device.kgsl ? "Qualcomm Adreno" : device.mali ? "Arm Mali" : "";
}

// A Mali model named by the system beats the one an earlier game start reported through its Vulkan driver.
inline void IdentifyMali(Device& device, std::string_view gl_renderer) {
    if (!DcpVulkanDriver::MaliModel(gl_renderer).empty()) device.gpu = {0, 0, std::string(gl_renderer)};
}

inline const char* FamilyName(std::string_view family) {
    if (family == "turnip") return "Mesa Turnip (Adreno)";
    if (family == "panvk") return "Mesa PanVK (Mali)";
    if (family == "qualcomm") return "Qualcomm (Adreno)";
    if (family == "system") return "System driver";
    return "Other";
}

} // namespace dcp::android_driver
