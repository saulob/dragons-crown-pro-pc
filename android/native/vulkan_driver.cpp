// SPDX-License-Identifier: GPL-2.0-or-later
#include "vulkan_driver.h"

#include <android/api-level.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <sys/system_properties.h>
#include <time.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <optional>
#include <string>

#include "dcp_android_log.h"
#include "vulkan_driver_load.h"
#include "vulkan_driver_policy.h"
#include "vulkan_loader.h"
#ifdef DCP_ADRENOTOOLS
#include <adrenotools/driver.h>
#include <hook/kgsl.h>
#endif

namespace {

using namespace DcpVulkanDriver;

struct Location {
    std::string dir;
    std::string library;
};

struct State {
    std::mutex mutex;
    bool configured = false;
    bool attempted = false;
    Request request = Request::Auto;
    std::string hook_dir;
    std::string health_dir;
    std::string selection;
    Location bundled;
    Location legacy;
    Location custom;
    Location extra;
    Facts facts;
    Choice choice;
    MemoryPlan memory;
    std::string memory_log;
    void* gipa = nullptr;
    std::string error;
    std::string loaded;
    std::string attempt_key;
    long long attempt_started = 0;
};

State& Driver() {
    static State state;
    return state;
}

std::string Text(const char* text) {
    return text ? text : "";
}

std::string WithSlash(std::string dir) {
    if (!dir.empty() && dir.back() != '/') dir += '/';
    return dir;
}

std::string Single(std::string text) {
    for (char& c : text) {
        if (c == '\n' || c == '\r') c = ' ';
    }
    return text;
}

long long NowMs() {
    timespec now{};
    clock_gettime(CLOCK_REALTIME, &now);
    return static_cast<long long>(now.tv_sec) * 1000 + now.tv_nsec / 1000000;
}

std::uint32_t ReadChipId() {
#ifdef DCP_ADRENOTOOLS
    const int fd = open("/dev/kgsl-3d0", O_RDWR | O_CLOEXEC);
    if (fd < 0) return 0;
    kgsl_devinfo info{};
    kgsl_device_getproperty property{};
    property.type = KGSL_PROP_DEVICE_INFO;
    property.value = &info;
    property.sizebytes = sizeof(info);
    const int result = ioctl(fd, IOCTL_KGSL_DEVICE_GETPROPERTY, &property);
    close(fd);
    return result == 0 ? info.chip_id : 0;
#else
    return 0;
#endif
}

std::string LibraryError(const std::string& path) {
    const int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return path + ": " + std::strerror(errno);
    unsigned char header[64] = {};
    const ssize_t got = read(fd, header, sizeof(header));
    close(fd);
    const std::string why = CheckElf(header, got > 0 ? static_cast<std::size_t>(got) : 0);
    return why.empty() ? why : path + ": " + why;
}

Package ReadPackage(const dcp_driver_package& in, Location& location) {
    Package package;
    location = {Text(in.dir), Text(in.library)};
    package.id = Text(in.id);
    package.name = Text(in.name);
    package.error = Text(in.error);
    package.family = ParseFamily(Text(in.family));
    package.generations = Text(in.generations);
    package.min_api = in.min_api;
    package.version = Text(in.version);
    package.library_sha256 = Text(in.library_sha256);
    package.page_size = in.page_size > 0 ? static_cast<std::size_t>(in.page_size) : 0;
    package.models = Text(in.models);
    package.memory_modes = Text(in.memory_modes);
    package.sysmem_gpus = Text(in.sysmem_gpus);
    package.experimental_gpus = Text(in.experimental_gpus);
    package.auto_gpus = Text(in.auto_gpus);
    if (!package.error.empty() || location.library.empty()) return package;
    if (!SafeLibraryName(location.library) || location.dir.empty() || !SafePackageId(package.id)) {
        package.error = "driver package " + package.name + " names an invalid library or id";
        return package;
    }
    const std::string why = LibraryError(WithSlash(location.dir) + location.library);
    package.ready = why.empty();
    if (!why.empty()) package.error = "driver package " + package.name + ": " + why;
    return package;
}

constexpr const char* kGpuFile = "gpu-identity";

GpuModel ReadGpu(const std::string& health_dir) {
    GpuModel gpu;
    if (health_dir.empty()) return gpu;
    FILE* in = std::fopen((WithSlash(health_dir) + kGpuFile).c_str(), "rb");
    if (!in) return gpu;
    char line[256];
    while (std::fgets(line, sizeof(line), in)) {
        std::string text(line);
        while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) text.pop_back();
        const std::size_t eq = text.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = text.substr(0, eq), value = text.substr(eq + 1);
        if (key == "vendor_id") gpu.vendor_id = static_cast<std::uint32_t>(std::strtoul(value.c_str(), nullptr, 0));
        else if (key == "device_id") gpu.device_id = static_cast<std::uint32_t>(std::strtoul(value.c_str(), nullptr, 0));
        else if (key == "name") gpu.name = value.substr(0, 127);
    }
    std::fclose(in);
    return gpu;
}

void WriteGpu(const std::string& health_dir, unsigned vendor_id, unsigned device_id, const std::string& name) {
    if (health_dir.empty()) return;
    const std::string path = WithSlash(health_dir) + kGpuFile;
    const std::string temp = path + ".tmp";
    FILE* out = std::fopen(temp.c_str(), "wb");
    if (!out) return;
    std::fprintf(out, "vendor_id=0x%04x\ndevice_id=0x%08x\nname=%s\n", vendor_id, device_id, Single(name).c_str());
    const bool written = std::fflush(out) == 0;
    std::fclose(out);
    if (!written || std::rename(temp.c_str(), path.c_str()) != 0) std::remove(temp.c_str());
}

void GatherDevice(State& s) {
    s.facts.kgsl_device = access("/dev/kgsl-3d0", F_OK) == 0;
    s.facts.chip_id = s.facts.kgsl_device ? ReadChipId() : 0;
    s.facts.mali_device = access("/dev/mali0", F_OK) == 0;
    s.facts.drm_render_node = access("/dev/dri/renderD128", F_OK) == 0;
    s.facts.api_level = android_get_device_api_level();
    const long page = sysconf(_SC_PAGESIZE);
    s.facts.page_size = page > 0 ? static_cast<std::size_t>(page) : 0;
    s.facts.gpu = ReadGpu(s.health_dir);
    s.facts.hooks_ready = false;
    s.facts.hooks_error.clear();
#ifdef DCP_ADRENOTOOLS
    if (s.hook_dir.empty()) {
        s.facts.hooks_error = "no libadrenotools hook directory";
    } else {
        for (const char* hook : {"libhook_impl.so", "libmain_hook.so"}) {
            const std::string why = LibraryError(WithSlash(s.hook_dir) + hook);
            if (!why.empty()) {
                s.facts.hooks_error = "libadrenotools hook " + why;
                break;
            }
        }
        s.facts.hooks_ready = s.facts.hooks_error.empty();
    }
#else
    s.facts.hooks_error = "this build has no libadrenotools (arm64 -Gpu builds only)";
#endif
}

const Location& LocationOf(const State& s, Source source) {
    switch (source) {
    case Source::Legacy: return s.legacy;
    case Source::Custom: return s.custom;
    case Source::Extra: return s.extra;
    default: return s.bundled;
    }
}

// The start record the launcher reads after the process ends: a start that presented no frame and ended in a crash, a
// timeout or an error is a failed start of that driver (DriverHealth.java).
void WriteAttempt(State& s, const char* stage, const std::string& reason) {
    if (s.health_dir.empty() || s.attempt_key.empty()) return;
    const Package* package = PackageOf(s.choice.source, s.facts);
    const std::string path = WithSlash(s.health_dir) + "attempt";
    const std::string temp = path + ".tmp";
    FILE* out = std::fopen(temp.c_str(), "wb");
    if (!out) return;
    std::fprintf(out, "key=%s\nsource=%s\nfamily=%s\nname=%s\nlibrary=%s\nstage=%s\nreason=%s\npid=%d\nstarted=%lld\n",
                 s.attempt_key.c_str(), SourceKey(s.choice.source), FamilyKey(s.choice.family),
                 Single(package ? package->name : "").c_str(), LocationOf(s, s.choice.source).library.c_str(), stage,
                 Single(reason).c_str(), static_cast<int>(getpid()), s.attempt_started);
    const bool written = std::fflush(out) == 0;
    std::fclose(out);
    if (!written || std::rename(temp.c_str(), path.c_str()) != 0) std::remove(temp.c_str());
}

void* LoadSystem(State& s) {
    void* library = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
    if (!library) {
        const char* why = dlerror();
        s.error = std::string("libvulkan.so not available: ") + (why ? why : "unknown error");
        return nullptr;
    }
    void* gipa = dlsym(library, "vkGetInstanceProcAddr");
    if (!gipa) s.error = "libvulkan.so has no vkGetInstanceProcAddr";
    s.loaded = "system libvulkan.so";
    return gipa;
}

#ifdef DCP_ADRENOTOOLS
class ProcessEnvironment final : public Environment {
public:
    std::optional<std::string> Get(const char* name) override {
        const char* value = std::getenv(name);
        if (!value) return std::nullopt;
        return std::string(value);
    }
    bool Set(const char* name, const std::string& value) override { return setenv(name, value.c_str(), 1) == 0; }
    void Unset(const char* name) override { unsetenv(name); }
    std::string Property(const char* name) override {
        char value[PROP_VALUE_MAX] = "";
        return __system_property_get(name, value) > 0 ? std::string(value) : std::string();
    }
};

std::string ReadMaps() {
    std::string text;
    FILE* maps = std::fopen("/proc/self/maps", "rb");
    if (!maps) return text;
    char buffer[16384];
    size_t got;
    while ((got = std::fread(buffer, 1, sizeof(buffer), maps)) > 0) text.append(buffer, got);
    std::fclose(maps);
    return text;
}

/// Asks the loaded library who it is; empty when the package answers, with its device and version in `identity`.
std::string VerifyPackage(PFN_vkGetInstanceProcAddr gipa, Family family, const std::string& mapped_name,
                          std::string& identity) {
    const auto create = reinterpret_cast<PFN_vkCreateInstance>(gipa(nullptr, "vkCreateInstance"));
    VkApplicationInfo application{};
    application.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    application.apiVersion = VK_API_VERSION_1_1;
    VkInstanceCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    info.pApplicationInfo = &application;
    VkInstance instance = VK_NULL_HANDLE;
    if (!create || create(&info, nullptr, &instance) != VK_SUCCESS) {
        return "vkCreateInstance failed on the loaded driver";
    }
    const auto destroy = reinterpret_cast<PFN_vkDestroyInstance>(gipa(instance, "vkDestroyInstance"));
    const auto enumerate =
        reinterpret_cast<PFN_vkEnumeratePhysicalDevices>(gipa(instance, "vkEnumeratePhysicalDevices"));
    const auto properties2 =
        reinterpret_cast<PFN_vkGetPhysicalDeviceProperties2>(gipa(instance, "vkGetPhysicalDeviceProperties2"));
    std::uint32_t count = 1;
    VkPhysicalDevice device = VK_NULL_HANDLE;
    const VkResult listed = enumerate ? enumerate(instance, &count, &device) : VK_ERROR_INITIALIZATION_FAILED;
    const bool ok = properties2 && (listed == VK_SUCCESS || listed == VK_INCOMPLETE);
    VkPhysicalDeviceDriverProperties driver{};
    driver.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES;
    VkPhysicalDeviceProperties2 properties{};
    properties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
    properties.pNext = &driver;
    if (ok && count) {
        properties2(device, &properties);
        identity = std::string(properties.properties.deviceName) + ", " + driver.driverName + " " + driver.driverInfo;
    }
    if (destroy) destroy(instance, nullptr);
    return LoadedDriverError(family, ok, ok ? count : 0, static_cast<std::uint32_t>(driver.driverID),
                             MapsName(ReadMaps(), mapped_name));
}
#endif

void* LoadPackage(State& s) {
#ifdef DCP_ADRENOTOOLS
    const Location& location = LocationOf(s, s.choice.source);
    const Package* package = PackageOf(s.choice.source, s.facts);
    const std::string& name = package->name;
    const std::string hooks = WithSlash(s.hook_dir);
    const std::string drivers = WithSlash(location.dir);
    WriteAttempt(s, "loading", "");
    ProcessEnvironment environment;
    std::string identity;
    const std::string mapped = "/" + package->id + "/" + location.library;
    const auto announce = [&](const TurnipDebugFlags& flags) {
        if (s.memory.why.empty()) return;
        const std::string asked = s.facts.memory_mode.empty() ? std::string("automatic") : s.facts.memory_mode;
        s.memory_log = "requested " + asked + ", " +
                       (s.memory.mode.empty() ? std::string("TU_DEBUG left as it was")
                        : flags.Applied() ? "asked the driver for " + s.memory.mode + " (TU_DEBUG=" + flags.Value() +
                                                "; the driver does not report its mode)"
                                          : "TU_DEBUG could not be set") +
                       "; " + s.memory.why;
        dcp_log("Vulkan driver: %s on chip %s: GPU memory mode %s", name.c_str(), ChipText(s.facts.chip_id).c_str(),
                s.memory_log.c_str());
    };
    const auto open = [&](std::string& error) -> void* {
        dlerror();
        void* library = adrenotools_open_libvulkan(RTLD_NOW, ADRENOTOOLS_DRIVER_CUSTOM, nullptr, hooks.c_str(),
                                                   drivers.c_str(), location.library.c_str(), nullptr, nullptr);
        if (!library) {
            const char* why = dlerror();
            error = "libadrenotools could not load " + location.library + " from package " + name + ": " +
                    (why ? why : "no linker message (namespace setup or hook load failed)");
            return nullptr;
        }
        void* gipa = dlsym(library, "vkGetInstanceProcAddr");
        if (!gipa) error = "the libadrenotools Vulkan loader has no vkGetInstanceProcAddr";
        return gipa;
    };
    const auto verify = [&](void* gipa) {
        const std::string why =
            VerifyPackage(reinterpret_cast<PFN_vkGetInstanceProcAddr>(gipa), s.choice.family, mapped, identity);
        return why.empty() ? why : "package " + name + ": " + why;
    };
    const LoadOutcome<void*> outcome = LoadWithMemoryMode<void*>(environment, s.memory.mode, announce, open, verify);
    if (!outcome.gipa) {
        s.error = outcome.error;
        return nullptr;
    }
    s.loaded = std::string(FamilyKey(s.choice.family)) + " " + name + " (" + location.library + "): " + identity;
    WriteAttempt(s, "instance", "");
    return outcome.gipa;
#else
    s.error = "this build has no libadrenotools";
    return nullptr;
#endif
}

void Load(State& s) {
    if (s.choice.refused) {
        s.error = s.choice.reason;
        return;
    }
    if (!s.choice.Custom()) {
        s.gipa = LoadSystem(s);
        return;
    }
    s.attempt_key = DriverKey(s.choice.source, s.facts);
    s.attempt_started = NowMs();
    s.gipa = LoadPackage(s);
    if (s.gipa) return;
    WriteAttempt(s, "failed", s.error);
    if (s.request != Request::Auto && !s.choice.recovery) return;
    s.choice.source = Source::System;
    s.choice.reason = "system driver (the driver package did not start: " + s.error + ")";
    s.memory = {};
    s.memory_log.clear();
    s.error.clear();
    s.gipa = LoadSystem(s);
}

void Copy(const std::string& text, char* out, size_t cap) {
    if (!out || !cap) return;
    std::snprintf(out, cap, "%s", text.c_str());
}

void Decide(State& s) {
    GatherDevice(s);
    s.choice = Choose(s.request, s.facts);
    s.memory = PlanMemory(s.request, s.choice, s.facts);
}

std::string PackageSummary(const Package& p, const char* none) {
    if (p.ready) return p.name + " [" + FamilyKey(p.family) + ", id " + p.id + "]";
    return p.error.empty() ? std::string(none) : p.error;
}

} // namespace

extern "C" int dcp_vulkan_driver_configure(const dcp_driver_selection* in, char* message, size_t cap) {
    State& s = Driver();
    std::lock_guard lock(s.mutex);
    static const dcp_driver_selection none{};
    const dcp_driver_selection& selection = in ? *in : none;
    std::string key = Text(selection.request) + '|' + Text(selection.hook_dir) + '|' + Text(selection.blocked) + '|' +
                      Text(selection.recommendation) + '|' + Text(selection.memory_mode);
    for (const dcp_driver_package* package :
         {&selection.bundled, &selection.legacy, &selection.custom, &selection.extra}) {
        key += '|' + Text(package->dir) + '|' + Text(package->library) + '|' + Text(package->error) + '|' +
               Text(package->id) + '|' + Text(package->version) + '|' + Text(package->library_sha256);
    }
    if (s.attempted) {
        const bool same = key == s.selection;
        const std::string& current = s.gipa ? s.loaded : s.error;
        Copy(same ? "Vulkan driver already loaded: " + current
                  : "this process already loaded a Vulkan driver (" + current +
                        "); the new selection applies to the next worker process",
             message, cap);
        return same ? 0 : -1;
    }
    s.selection = key;
    s.request = ParseRequest(Text(selection.request));
    s.hook_dir = Text(selection.hook_dir);
    s.health_dir = Text(selection.health_dir);
    s.facts = {};
    s.facts.bundled = ReadPackage(selection.bundled, s.bundled);
    s.facts.legacy = ReadPackage(selection.legacy, s.legacy);
    s.facts.custom = ReadPackage(selection.custom, s.custom);
    s.facts.extra = ReadPackage(selection.extra, s.extra);
    s.facts.custom_present = !s.custom.library.empty() || !s.facts.custom.error.empty();
    s.facts.blocked = Text(selection.blocked);
    s.facts.recommendation = Text(selection.recommendation);
    const std::string memory = Text(selection.memory_mode);
    s.facts.memory_mode = memory == "sysmem" || memory == "gmem" ? memory : std::string();
    s.configured = true;
    Decide(s);
    Copy(s.choice.reason, message, cap);
    dcp_log("Vulkan driver: request=%s api=%d kgsl=%d chip=%s adreno=%d gpu=\"%s\" mali=%d -> %s", RequestKey(s.request),
            s.facts.api_level, s.facts.kgsl_device ? 1 : 0, ChipText(s.facts.chip_id).c_str(),
            ResolveAdrenoModel(s.facts), s.facts.gpu.name.c_str(), s.facts.mali_device ? 1 : 0, s.choice.reason.c_str());
    return 0;
}

extern "C" void* dcp_vulkan_driver_gipa(char* error, size_t cap) {
    State& s = Driver();
    std::lock_guard lock(s.mutex);
    if (!s.attempted) {
        s.attempted = true;
        if (!s.configured) Decide(s);
        Load(s);
        if (s.gipa) {
            dcp_log("Vulkan driver: loaded %s; selection: %s", s.loaded.c_str(), s.choice.reason.c_str());
        } else {
            dcp_log("Vulkan driver: load failed: %s; selection: %s", s.error.c_str(), s.choice.reason.c_str());
        }
    }
    if (!s.gipa) Copy(s.error, error, cap);
    return s.gipa;
}

extern "C" void dcp_vulkan_driver_describe(char* text, size_t cap) {
    State& s = Driver();
    std::lock_guard lock(s.mutex);
    if (!s.configured && !s.attempted) Decide(s);
    std::string out = "driver request: " + std::string(RequestKey(s.request)) + "\n";
    out += "Android API: " + std::to_string(s.facts.api_level) + "\n";
    out += "KGSL GPU device: " + std::string(s.facts.kgsl_device ? "present" : "absent");
    if (s.facts.kgsl_device) {
        const int model = ResolveAdrenoModel(s.facts);
        out += " (chip id " + ChipText(s.facts.chip_id) + ", Adreno generation " +
               std::to_string(ChipGeneration(s.facts.chip_id)) + (model ? ", Adreno " + std::to_string(model) : "") + ")";
    }
    out += "\nMali GPU device: " + std::string(s.facts.mali_device ? "present" : "absent") +
           (s.facts.drm_render_node ? ", DRM render node present" : "");
    out += "\nGPU from an earlier start: " +
           (s.facts.gpu.name.empty() ? std::string("unknown") : s.facts.gpu.name + " (vendor " + ChipText(s.facts.gpu.vendor_id) +
                                                                     ", device " + ChipText(s.facts.gpu.device_id) + ")");
    out += "\nmemory page size: " + std::to_string(s.facts.page_size / 1024) + " KiB";
    out += "\ncompatibility: " + std::string(Compatibility(s.facts)) + "\n";
    out += "bundled Turnip: " + PackageSummary(s.facts.bundled, "none in this build") + "\n";
    out += "bundled Turnip Legacy: " + PackageSummary(s.facts.legacy, "none in this build") + "\n";
    if (s.facts.recommendation.empty()) {
        out += "bundled driver chosen by hand: " + PackageSummary(s.facts.extra, "none selected") + "\n";
    } else {
        out += "bundled driver recommended for this device: " + PackageSummary(s.facts.extra, "not available") + " (" +
               Single(s.facts.recommendation) + ")\n";
    }
    out += "imported driver: " + PackageSummary(s.facts.custom, "none selected") + "\n";
    out += "libadrenotools hooks: " + (s.facts.hooks_ready ? std::string("ready") : s.facts.hooks_error) + "\n";
    if (!s.facts.blocked.empty()) out += "failed at an earlier start: " + Single(s.facts.blocked) + "\n";
    out += "selection: " + s.choice.reason + "\n";
    if (!s.memory.why.empty()) {
        out += "GPU memory mode: " +
               (s.attempted ? s.memory_log
                            : (s.memory.mode.empty() ? std::string("left to the driver") : s.memory.mode) + "; " +
                                  s.memory.why) +
               "\n";
    }
    if (s.attempted) out += "loaded: " + (s.gipa ? s.loaded : "FAILED: " + s.error) + "\n";
    Copy(out, text, cap);
}

extern "C" int dcp_vulkan_driver_is_turnip(void) {
    State& s = Driver();
    std::lock_guard lock(s.mutex);
    return s.gipa && s.choice.Custom() && s.choice.family == Family::Turnip ? 1 : 0;
}

extern "C" void dcp_vulkan_driver_identity(char* text, size_t cap) {
    State& s = Driver();
    std::lock_guard lock(s.mutex);
    if (!s.configured && !s.attempted) Decide(s);
    const bool custom = s.choice.Custom() && (!s.attempted || s.gipa);
    const Package* package = custom ? PackageOf(s.choice.source, s.facts) : nullptr;
    std::string out = "driver_key=" + (custom ? DriverKey(s.choice.source, s.facts) : std::string("system")) + "\n";
    out += "driver_source=" + std::string(custom ? SourceKey(s.choice.source) : "system") + "\n";
    out += "driver_family=" + std::string(custom ? FamilyKey(s.choice.family) : "system") + "\n";
    out += "driver_name=" + Single(package ? package->name : "System driver") + "\n";
    out += "driver_request=" + std::string(RequestKey(s.request)) + "\n";
    out += "driver_reason=" + Single(s.choice.reason) + "\n";
    if (s.choice.recovery) out += "driver_recovery=1\n";
    if (custom && !s.memory.mode.empty()) out += "driver_memory_mode=" + s.memory.mode + "\n";
    Copy(out, text, cap);
}

extern "C" int dcp_vulkan_driver_adreno_model(const char* health_dir) {
    Facts facts;
    facts.kgsl_device = access("/dev/kgsl-3d0", F_OK) == 0;
    facts.chip_id = facts.kgsl_device ? ReadChipId() : 0;
    facts.gpu = ReadGpu(Text(health_dir));
    return ResolveAdrenoModel(facts);
}

extern "C" void dcp_vulkan_driver_device_ready(unsigned vendor_id, unsigned device_id, const char* device_name) {
    State& s = Driver();
    std::lock_guard lock(s.mutex);
    WriteGpu(s.health_dir, vendor_id, device_id, Text(device_name));
    if (s.gipa && s.choice.Custom()) WriteAttempt(s, "device", "");
}

extern "C" void dcp_vulkan_driver_fatal_stop(const char* what, unsigned long long frames_shown) {
    State& s = Driver();
    std::unique_lock lock(s.mutex, std::try_to_lock);
    if (!lock.owns_lock() || frames_shown > 0 || !s.gipa || !s.choice.Custom()) return;
    WriteAttempt(s, "fatal", Text(what));
}

extern "C" int dcp_vulkan_driver_take_diagnostics_request(void) {
    State& s = Driver();
    std::lock_guard lock(s.mutex);
    return !s.health_dir.empty() && std::remove((WithSlash(s.health_dir) + "diagnose").c_str()) == 0 ? 1 : 0;
}

extern "C" void dcp_vulkan_driver_cache_identity(dcp_driver_cache_identity* out) {
    if (!out) return;
    State& s = Driver();
    std::lock_guard lock(s.mutex);
    const bool custom = s.gipa && s.choice.Custom();
    const Package* package = custom ? PackageOf(s.choice.source, s.facts) : nullptr;
    Copy(package ? DriverKey(s.choice.source, s.facts) : std::string("system"), out->key, sizeof(out->key));
    Copy(package ? package->version : std::string(), out->version, sizeof(out->version));
    Copy(package ? package->library_sha256 : std::string(), out->library_sha256, sizeof(out->library_sha256));
}

extern "C" void dcp_vulkan_driver_device(dcp_driver_device* out) {
    if (!out) return;
    State& s = Driver();
    std::lock_guard lock(s.mutex);
    if (!s.configured && !s.attempted) Decide(s);
    out->api_level = s.facts.api_level;
    out->kgsl = s.facts.kgsl_device ? 1 : 0;
    out->chip_id = s.facts.chip_id;
    out->adreno_generation = ChipGeneration(s.facts.chip_id);
    out->mali = s.facts.mali_device ? 1 : 0;
    out->drm_render_node = s.facts.drm_render_node ? 1 : 0;
    out->hooks_ready = s.facts.hooks_ready ? 1 : 0;
    out->page_size = static_cast<long>(s.facts.page_size);
    out->gpu_vendor_id = s.facts.gpu.vendor_id;
    out->gpu_device_id = s.facts.gpu.device_id;
    Copy(s.facts.gpu.name, out->gpu_name, sizeof(out->gpu_name));
}
