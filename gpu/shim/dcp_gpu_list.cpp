// SPDX-License-Identifier: GPL-2.0-or-later
// The launcher's list of Vulkan devices the renderer can use (the Graphics card row), and the check that Vulkan can run
// the renderer at all.

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "common/types.h"
#include "dcp_gpu_probe.h"
#include "dcp_renderer.h"
#include "dcp_settings.h"
#include "dcp_vulkan_compat.h"
#include "dcp_vulkan_probe.h"
#include "video_core/renderer_vulkan/vk_compat_device.h"
#include "video_core/renderer_vulkan/vk_platform.h"

namespace {

// Kept for the life of the process: the game's own instance loads the same driver modules afterwards.
std::unique_ptr<vk::detail::DynamicLoader> g_loader;

// The probe loads its commands into the shared dispatcher; it is put back as found so no command of the destroyed probe
// instance stays in it.
class VulkanSource final : public DcpVulkanProbe::Source {
public:
    VulkanSource() : saved_(VULKAN_HPP_DEFAULT_DISPATCHER) {}
    ~VulkanSource() override {
        instance_.reset();
        VULKAN_HPP_DEFAULT_DISPATCHER = saved_;
    }

    bool OpenLoader() override {
        if (!g_loader || !g_loader->success()) {
            g_loader = std::make_unique<vk::detail::DynamicLoader>();
        }
        return g_loader->success();
    }

    bool LoadEntryPoints() override {
        const auto get_proc = g_loader->getProcAddress<PFN_vkGetInstanceProcAddr>("vkGetInstanceProcAddr");
        if (!get_proc) {
            return false;
        }
        VULKAN_HPP_DEFAULT_DISPATCHER.init(get_proc);
        return true;
    }

    bool QueryInstanceVersion(u32& version, int& code) override {
        version = VK_API_VERSION_1_0;
        if (!VULKAN_HPP_DEFAULT_DISPATCHER.vkEnumerateInstanceVersion) {
            return true;
        }
        const auto [result, value] = vk::enumerateInstanceVersion();
        code = static_cast<int>(result);
        if (result != vk::Result::eSuccess) {
            return false;
        }
        version = value;
        loader_version_ = value;
        return true;
    }

    DcpVulkanProbe::InstanceOutcome CreateInstance(int& code) override {
        // Every profile's structures may be queried up to 1.3; each is then judged at its own version.
        instance_version_ = std::min<u32>(loader_version_, Vulkan::TargetVulkanApiVersion);
        auto [result, instance] = Vulkan::CreateProbeInstance(instance_version_);
        code = static_cast<int>(result);
        if (result == vk::Result::eErrorIncompatibleDriver) {
            return DcpVulkanProbe::InstanceOutcome::IncompatibleDriver;
        }
        if (result != vk::Result::eSuccess) {
            return DcpVulkanProbe::InstanceOutcome::Failed;
        }
        instance_ = std::move(instance);
        return DcpVulkanProbe::InstanceOutcome::Created;
    }

    bool EnumerateDevices(std::vector<DcpVulkanProbe::Device>& devices, int& code) override {
        const auto [result, physical_devices] = instance_->enumeratePhysicalDevices();
        code = static_cast<int>(result);
        if (result != vk::Result::eSuccess) {
            return false;
        }
        const VulkanCompat::Overrides overrides = Vulkan::Compat::RequestFor(VulkanCompat::Profile::Auto).overrides;
        for (const vk::PhysicalDevice physical : physical_devices) {
            devices.push_back(Describe(physical, overrides));
        }
        return true;
    }

private:
    DcpVulkanProbe::Device Describe(vk::PhysicalDevice physical, const VulkanCompat::Overrides& overrides) const {
        using VulkanCompat::Profile;
        VulkanCompat::DeviceInfo info = Vulkan::Compat::QueryDeviceInfo(physical, loader_version_, instance_version_);
        DcpVulkanProbe::Device device;
        device.name = info.name;
        device.device_version = info.device_version;
        for (const Profile profile : {Profile::Auto, Profile::Vulkan13, Profile::Vulkan12, Profile::Vulkan11}) {
            info.instance_version = VulkanCompat::InstanceApiFor(profile, loader_version_);
            const VulkanCompat::Decision decision = VulkanCompat::Negotiate(info, profile, overrides);
            if (decision.supported) {
                device.profiles |= 1u << unsigned(profile);
            }
            if (profile == Profile::Auto) {
                device.auto_profile = int(decision.profile);
            }
            device.missing[size_t(profile)] = VulkanCompat::Join(decision.missing);
        }
        device.usable = device.Supports(Profile::Auto);
        return device;
    }

    vk::detail::DispatchLoaderDynamic saved_;
    vk::UniqueInstance instance_;
    u32 loader_version_ = VK_API_VERSION_1_0;
    u32 instance_version_ = VK_API_VERSION_1_0;
};

// A success is remembered; a failure is asked again, as the player may install a driver and press Play again.
DcpVulkanProbe::Report ProbeVulkan() {
    static std::mutex lock;
    static std::optional<DcpVulkanProbe::Report> usable;
    const std::lock_guard guard(lock);
    if (usable) {
        return *usable;
    }
    VulkanSource source;
    DcpVulkanProbe::Report report = DcpVulkanProbe::Run(source, Vulkan::MinimumVulkanApiVersion);
    if (report.available()) {
        usable = report;
    }
    return report;
}

struct VulkanCheck {
    bool ok = true;
    /// Vulkan runs here, only not with the level asked for: nothing may take another renderer for it.
    bool profile_problem = false;
    DcpVulkanProbe::Problem problem;
};

VulkanCheck CheckVulkan(VulkanCompat::Profile saved_profile, const std::string& card) {
    VulkanCheck check;
    const DcpVulkanProbe::Report report = ProbeVulkan();
    if (!report.available()) {
        check.ok = false;
        check.problem = DcpVulkanProbe::Describe(report, Vulkan::MinimumVulkanApiVersion);
        return check;
    }
    const VulkanCompat::Profile profile = Vulkan::Compat::RequestFor(saved_profile).profile;
    const DcpVulkanProbe::ProfileCheck profile_check = DcpVulkanProbe::CheckProfile(report, profile, card);
    if (!profile_check.ok) {
        check.ok = false;
        check.profile_problem = true;
        check.problem = DcpVulkanProbe::DescribeProfile(profile_check, profile);
    }
    return check;
}

int Report(const VulkanCheck& check, char* cause, size_t cause_size, char* advice, size_t advice_size) {
    if (check.ok) {
        return 1;
    }
    std::printf("Graphics: %s %s\n", check.problem.cause.c_str(), check.problem.advice.c_str());
    std::snprintf(cause, cause_size, "%s", check.problem.cause.c_str());
    std::snprintf(advice, advice_size, "%s", check.problem.advice.c_str());
    return 0;
}

VulkanCompat::Profile SavedProfile(const DcpSettings::Values& values) {
    return DcpRenderer::VulkanProfile(DcpRenderer::Choice(values.renderer.load()));
}

} // namespace

extern "C" int dcp_check_vulkan(char* cause, size_t cause_size, char* advice, size_t advice_size) {
    const DcpSettings::Values& values = DcpSettings::Get();
    return Report(CheckVulkan(SavedProfile(values), values.graphics_card), cause, cause_size, advice, advice_size);
}

extern "C" int dcp_vulkan_profile_blocks(void) {
    const DcpSettings::Values& values = DcpSettings::Get();
    return CheckVulkan(SavedProfile(values), values.graphics_card).profile_problem;
}

// Vulkan stops the start only when the Renderer setting needs it: a Vulkan level chosen by name must run, and Auto
// takes another renderer only when no Vulkan level does.
extern "C" int dcp_check_renderer(const char* settings_file, char* cause, size_t cause_size,
                                  char* advice, size_t advice_size) {
    DcpSettings::Values values;
    DcpSettings::Read(settings_file ? settings_file : "", values);
    const VulkanCompat::Profile profile = SavedProfile(values);
    switch (DcpRenderer::Choice(values.renderer.load())) {
    case DcpRenderer::OpenGL:
    case DcpRenderer::Direct3D11:
        return 1;
    case DcpRenderer::Auto: {
        const VulkanCheck check = CheckVulkan(profile, values.graphics_card);
        return check.profile_problem ? Report(check, cause, cause_size, advice, advice_size) : 1;
    }
    default:
        return Report(CheckVulkan(profile, values.graphics_card), cause, cause_size, advice, advice_size);
    }
}

extern "C" void dcp_gpu_probe(DcpGpuProbe* out) {
    const DcpVulkanProbe::Report report = ProbeVulkan();
    std::printf("%s\n", DcpVulkanProbe::SummaryLine(report).c_str());
    std::fflush(nullptr);
    std::memset(out, 0, sizeof(*out));
    out->status = static_cast<int>(report.status);
    out->api_version = report.api_version;
    out->code = report.code;
    for (const std::string& name : DcpVulkanProbe::UsableNames(report, DCP_GPU_PROBE_MAX)) {
        const int index = out->count++;
        std::snprintf(out->names[index], sizeof(out->names[0]), "%s", name.c_str());
        const auto device = std::find_if(report.devices.begin(), report.devices.end(),
                                         [&](const DcpVulkanProbe::Device& d) { return d.usable && d.name == name; });
        out->profiles[index] = device->profiles;
        out->auto_profiles[index] = device->auto_profile;
        out->device_versions[index] = device->device_version;
        for (size_t p = 0; p < DCP_GPU_PROBE_PROFILES; ++p) {
            std::snprintf(out->missing[index][p], sizeof(out->missing[0][0]), "%s", device->missing[p].c_str());
        }
        std::printf("Launcher: startup: vulkan probe card %d api=%u.%u auto=%s vulkan13=%d vulkan12=%d vulkan11=%d\n",
                    index, VulkanCompat::ApiMajor(device->device_version), VulkanCompat::ApiMinor(device->device_version),
                    std::string(VulkanCompat::ProfileKey(VulkanCompat::Profile(device->auto_profile))).c_str(),
                    device->Supports(VulkanCompat::Profile::Vulkan13), device->Supports(VulkanCompat::Profile::Vulkan12),
                    device->Supports(VulkanCompat::Profile::Vulkan11));
    }
}
