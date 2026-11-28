#pragma once

#include <array>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <system_error>
#include <vector>

#include "dcp_gpu_probe.h"
#include "dcp_graphics.h"
#include "dcp_renderer.h"
#include "dcp_vulkan_compat.h"
#include "dcp_vulkan_probe.h"

namespace dcp {

// What the Graphics card row can show. The launcher never needs Vulkan to open: a card list that could not be made is
// empty, and the saved choice is left as it is.
// What one card's Vulkan Compatibility row can offer.
struct CardProfiles {
    std::string name;
    unsigned profiles = 0;
    int auto_profile = 0;
    unsigned device_version = 0;
    std::array<std::string, DCP_GPU_PROBE_PROFILES> missing{};

    bool Supports(VulkanCompat::Profile profile) const {
        return profiles & (1u << unsigned(profile));
    }
};

struct GraphicsCards {
    enum class State { kNotAsked, kSkipped, kInterrupted, kProbed };
    State state = State::kNotAsked;
    DcpVulkanProbe::Status vulkan = DcpVulkanProbe::Status::LoaderMissing;
    std::vector<std::string> names;
    std::vector<CardProfiles> cards;

    // The card the game takes: the saved one, else the first.
    const CardProfiles* Selected(const std::string& saved) const {
        for (const CardProfiles& card : cards) {
            if (card.name == saved) {
                return &card;
            }
        }
        return cards.empty() ? nullptr : &cards.front();
    }
};

inline constexpr char kGpuProbeMarker[] = "gpu_probe.pending";

// The probe runs on the UI thread and freezes the window while it does, so it waits until the launcher has drawn a few
// complete frames.
inline constexpr int kProbeAfterFrames = 3;
inline constexpr double kProbeAfterSeconds = 0.5;
inline bool GraphicsProbeDue(int frames_shown, double seconds_shown) {
    return frames_shown >= kProbeAfterFrames && seconds_shown >= kProbeAfterSeconds;
}

// Asks Vulkan for the cards once. `skip` leaves Vulkan alone (software recovery). The marker file exists only while the
// probe runs: a driver that ends the process inside it leaves the marker, and the next start does not ask again.
inline GraphicsCards DetectGraphicsCards(bool skip, const std::filesystem::path& marker, const std::function<void()>& before,
                                         const std::function<DcpGpuProbe()>& probe) {
    GraphicsCards cards;
    if (skip) {
        cards.state = GraphicsCards::State::kSkipped;
        return cards;
    }
    std::error_code ec;
    if (std::filesystem::exists(marker, ec)) {
        cards.state = GraphicsCards::State::kInterrupted;
        return cards;
    }
    {
        std::ofstream pending(marker, std::ios::binary | std::ios::trunc);
        pending << "graphics card detection started\n";
    }
    if (before) {
        before();
    }
    const DcpGpuProbe result = probe();
    std::filesystem::remove(marker, ec);
    cards.state = GraphicsCards::State::kProbed;
    cards.vulkan = static_cast<DcpVulkanProbe::Status>(result.status);
    cards.names = DcpGraphics::GpuChoices({result.names, result.names + result.count});
    for (int i = 0; i < result.count && i < DCP_GPU_PROBE_MAX; ++i) {
        if (!result.names[i][0]) {
            continue;
        }
        CardProfiles card;
        card.name = result.names[i];
        card.profiles = result.profiles[i];
        card.auto_profile = result.auto_profiles[i];
        card.device_version = result.device_versions[i];
        for (size_t p = 0; p < card.missing.size(); ++p) {
            card.missing[p] = result.missing[i][p];
        }
        cards.cards.push_back(std::move(card));
    }
    return cards;
}

// The English text the Graphics card row shows when there is no card to choose; empty when there are cards.
inline const char* GraphicsCardsProblem(const GraphicsCards& cards) {
    using State = GraphicsCards::State;
    using Status = DcpVulkanProbe::Status;
    if (!cards.names.empty()) {
        return "";
    }
    switch (cards.state) {
    case State::kNotAsked: return "No graphics card found";
    case State::kSkipped: return "Graphics card detection is off in software recovery mode";
    case State::kInterrupted: return "Graphics card detection was skipped (it did not finish last time)";
    case State::kProbed: break;
    }
    switch (cards.vulkan) {
    case Status::ApiTooOld: return "This system does not support Vulkan 1.1";
    case Status::NoUsableDevice: return "No graphics card found";
    case Status::Available: return "No graphics card found";
    default: return "Vulkan is not available on this system";
    }
}

// The line under the Renderer row, English (formatted after translation): empty when there is nothing to say.
// `format` takes the Vulkan level, then (for one the card cannot run) what it lacks.
struct RendererNote {
    const char* format = "";
    std::string profile;
    std::string missing;
};

// A Vulkan level the card cannot run is still offered, marked; Auto never is, as it can take another renderer.
inline bool RendererUnsupported(const CardProfiles* card, DcpRenderer::Choice choice) {
    return card && choice != DcpRenderer::Auto && DcpRenderer::IsVulkan(choice) &&
           !card->Supports(DcpRenderer::VulkanProfile(choice));
}

inline RendererNote RendererRowNote(const GraphicsCards& cards, const std::string& saved_card,
                                    DcpRenderer::Choice choice) {
    using VulkanCompat::Profile;
    if (!DcpRenderer::IsVulkan(choice)) {
        return {};
    }
    const CardProfiles* card = cards.Selected(saved_card);
    if (choice == DcpRenderer::Auto) {
        if (card && card->Supports(Profile::Auto)) {
            return {"Auto uses %s on this graphics card.",
                    std::string(VulkanCompat::ProfileName(Profile(card->auto_profile))), {}};
        }
        if (cards.state == GraphicsCards::State::kProbed && cards.cards.empty()) {
            return {"Auto uses OpenGL: no graphics card here can run the Vulkan renderer.", {}, {}};
        }
        return {};
    }
    if (!RendererUnsupported(card, choice)) {
        return {};
    }
    const Profile profile = DcpRenderer::VulkanProfile(choice);
    return {"This graphics card cannot use %s. Missing: %s.", std::string(VulkanCompat::ProfileName(profile)),
            card->missing[size_t(profile)]};
}

} // namespace dcp
