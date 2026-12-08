// SPDX-License-Identifier: GPL-2.0-or-later
#include "vulkan_driver.h"

#include <dlfcn.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>

#include "dcp_android_log.h"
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
    std::string selection;
    Location bundled;
    Location imported;
    Facts facts;
    Choice choice;
    void* gipa = nullptr;
    std::string error;
    std::string loaded;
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

Package ReadPackage(const dcp_driver_package* in, Location& location) {
    Package package;
    location = {};
    if (!in) return package;
    location = {Text(in->dir), Text(in->library)};
    package.name = Text(in->name);
    package.error = Text(in->error);
    if (!package.error.empty() || location.library.empty()) return package;
    if (!SafeLibraryName(location.library) || location.dir.empty()) {
        package.error = "Turnip package " + package.name + " names an invalid library";
        return package;
    }
    const std::string why = LibraryError(WithSlash(location.dir) + location.library);
    package.ready = why.empty();
    if (!why.empty()) package.error = "Turnip package " + package.name + ": " + why;
    return package;
}

void GatherDevice(State& s) {
    s.facts.kgsl_device = access("/dev/kgsl-3d0", F_OK) == 0;
    s.facts.chip_id = s.facts.kgsl_device ? ReadChipId() : 0;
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
/// Asks the loaded library who it is; empty when Turnip answers, with its device and version in `identity`.
std::string VerifyTurnip(PFN_vkGetInstanceProcAddr gipa, std::string& identity) {
    const auto create = reinterpret_cast<PFN_vkCreateInstance>(gipa(nullptr, "vkCreateInstance"));
    VkApplicationInfo application{};
    application.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    application.apiVersion = VK_API_VERSION_1_1;
    VkInstanceCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    info.pApplicationInfo = &application;
    VkInstance instance = VK_NULL_HANDLE;
    if (!create || create(&info, nullptr, &instance) != VK_SUCCESS) return LoadedDriverError(false, 0, 0);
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
    return LoadedDriverError(ok, ok ? count : 0, static_cast<std::uint32_t>(driver.driverID));
}
#endif

void* LoadTurnip(State& s) {
#ifdef DCP_ADRENOTOOLS
    const bool imported = s.choice.source == Source::Imported;
    const Location& location = imported ? s.imported : s.bundled;
    const std::string& name = imported ? s.facts.imported.name : s.facts.bundled.name;
    const std::string hooks = WithSlash(s.hook_dir);
    const std::string drivers = WithSlash(location.dir);
    dlerror();
    void* library = adrenotools_open_libvulkan(RTLD_NOW, ADRENOTOOLS_DRIVER_CUSTOM, nullptr, hooks.c_str(),
                                               drivers.c_str(), location.library.c_str(), nullptr, nullptr);
    if (!library) {
        const char* why = dlerror();
        s.error = "libadrenotools could not load " + location.library + " from package " + name + ": " +
                  (why ? why : "no linker message (namespace setup or hook load failed)");
        return nullptr;
    }
    void* gipa = dlsym(library, "vkGetInstanceProcAddr");
    if (!gipa) {
        s.error = "the libadrenotools Vulkan loader has no vkGetInstanceProcAddr";
        return nullptr;
    }
    std::string identity;
    const std::string why = VerifyTurnip(reinterpret_cast<PFN_vkGetInstanceProcAddr>(gipa), identity);
    if (!why.empty()) {
        s.error = "package " + name + ": " + why;
        return nullptr;
    }
    s.loaded = "Turnip " + name + " (" + location.library + "): " + identity;
    return gipa;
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
    if (!s.choice.Turnip()) {
        s.gipa = LoadSystem(s);
        return;
    }
    s.gipa = LoadTurnip(s);
    if (s.gipa || s.request != Request::Auto) return;
    s.choice.source = Source::System;
    s.choice.reason = "system driver (Turnip did not start: " + s.error + ")";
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
}

} // namespace

extern "C" int dcp_vulkan_driver_configure(const char* request, const char* hook_dir,
                                           const dcp_driver_package* bundled, const char* bundled_generations,
                                           const dcp_driver_package* imported, char* message, size_t cap) {
    State& s = Driver();
    std::lock_guard lock(s.mutex);
    std::string selection = Text(request) + '|' + Text(hook_dir) + '|' + Text(bundled_generations);
    for (const dcp_driver_package* package : {bundled, imported}) {
        if (package) selection += '|' + Text(package->dir) + '|' + Text(package->library) + '|' + Text(package->error);
    }
    if (s.attempted) {
        const bool same = selection == s.selection;
        const std::string& current = s.gipa ? s.loaded : s.error;
        Copy(same ? "Vulkan driver already loaded: " + current
                  : "this process already loaded a Vulkan driver (" + current +
                        "); the new selection applies to the next worker process",
             message, cap);
        return same ? 0 : -1;
    }
    s.selection = selection;
    s.request = ParseRequest(Text(request));
    s.hook_dir = Text(hook_dir);
    s.facts = {};
    s.facts.bundled = ReadPackage(bundled, s.bundled);
    s.facts.bundled_generations = Text(bundled_generations);
    s.facts.imported = ReadPackage(imported, s.imported);
    s.facts.imported_present = !s.imported.library.empty() || !s.facts.imported.error.empty();
    s.configured = true;
    Decide(s);
    Copy(s.choice.reason, message, cap);
    dcp_log("Vulkan driver: request=%s kgsl=%d chip=%s -> %s", RequestKey(s.request), s.facts.kgsl_device ? 1 : 0,
            ChipText(s.facts.chip_id).c_str(), s.choice.reason.c_str());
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
            dcp_log("Vulkan driver: loaded %s", s.loaded.c_str());
        } else {
            dcp_log("Vulkan driver: load failed: %s", s.error.c_str());
        }
    }
    if (!s.gipa) Copy(s.error, error, cap);
    return s.gipa;
}

extern "C" void dcp_vulkan_driver_describe(char* text, size_t cap) {
    State& s = Driver();
    std::lock_guard lock(s.mutex);
    if (!s.configured && !s.attempted) Decide(s);
    const auto package = [](const Package& p, const char* none) {
        if (p.ready) return p.name;
        return p.error.empty() ? std::string(none) : p.error;
    };
    std::string out = "driver request: " + std::string(RequestKey(s.request)) + "\n";
    out += "KGSL GPU device: " + std::string(s.facts.kgsl_device ? "present" : "absent");
    if (s.facts.kgsl_device) {
        out += " (chip id " + ChipText(s.facts.chip_id) + ", Adreno generation " +
               std::to_string(ChipGeneration(s.facts.chip_id)) + ")";
    }
    out += "\ncompatibility: " + std::string(Compatibility(s.facts)) + "\n";
    out += "bundled Turnip: " + package(s.facts.bundled, "none in this build") + "\n";
    out += "imported Turnip: " + package(s.facts.imported, "none") + "\n";
    out += "libadrenotools hooks: " + (s.facts.hooks_ready ? std::string("ready") : s.facts.hooks_error) + "\n";
    out += "selection: " + s.choice.reason + "\n";
    if (s.attempted) out += "loaded: " + (s.gipa ? s.loaded : "FAILED: " + s.error) + "\n";
    Copy(out, text, cap);
}

extern "C" int dcp_vulkan_driver_is_turnip(void) {
    State& s = Driver();
    std::lock_guard lock(s.mutex);
    return s.gipa && s.choice.Turnip() ? 1 : 0;
}
