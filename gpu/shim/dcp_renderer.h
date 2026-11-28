// SPDX-License-Identifier: GPL-2.0-or-later
// Which renderer runs the game: the Renderer setting as dcp.ini stores it, and how it resolves.
#pragma once

#include <array>
#include <atomic>
#include <string>
#include <string_view>

#include "dcp_vulkan_compat.h"

namespace DcpRenderer {

#ifdef _WIN32
inline constexpr bool Direct3D11Available = true;
#else
inline constexpr bool Direct3D11Available = false;
#endif

enum Choice : int { Auto = 0, Vulkan13, Vulkan12, Vulkan11, OpenGL, Direct3D11, ChoiceCount };
inline constexpr std::array<std::string_view, ChoiceCount> ChoiceKeys = {"auto",     "vulkan13", "vulkan12",
                                                                         "vulkan11", "opengl",   "d3d11"};
/// Retired with the Vulkan Compatibility setting; read only to carry an older dcp.ini over.
inline constexpr char LegacyVulkanCompatibilityKey[] = "vulkan_compatibility";

inline bool IsVulkan(Choice choice) {
    return choice == Auto || choice == Vulkan13 || choice == Vulkan12 || choice == Vulkan11;
}

/// The Vulkan level the choice asks for (Auto: the best the card offers).
inline VulkanCompat::Profile VulkanProfile(Choice choice) {
    switch (choice) {
    case Vulkan13:
        return VulkanCompat::Profile::Vulkan13;
    case Vulkan12:
        return VulkanCompat::Profile::Vulkan12;
    case Vulkan11:
        return VulkanCompat::Profile::Vulkan11;
    default:
        return VulkanCompat::Profile::Auto;
    }
}

/// A current key, or nothing; Direct3D 11 counts only where it exists.
inline bool FindChoice(std::string_view text, Choice& choice, bool direct3d11_available = Direct3D11Available) {
    for (std::size_t i = 0; i < ChoiceKeys.size(); ++i) {
        if (ChoiceKeys[i] == text && (Choice(i) != Direct3D11 || direct3d11_available)) {
            choice = Choice(i);
            return true;
        }
    }
    return false;
}

/// The choice a dcp.ini stands for, also one written before Renderer and Vulkan Compatibility were one setting:
/// `vulkan` and `auto` take the explicit Vulkan level the retired key named, and anything unknown is Auto.
/// `vulkan_compatibility` is empty when the file has no such key.
inline Choice Migrate(std::string_view renderer, std::string_view vulkan_compatibility,
                      bool direct3d11_available = Direct3D11Available) {
    if (renderer == "direct3d11") {
        renderer = "d3d11";
    }
    Choice choice = Auto;
    if (FindChoice(renderer, choice, direct3d11_available) && choice != Auto) {
        return choice;
    }
    if (renderer == "d3d11") {
        return Auto;
    }
    switch (VulkanCompat::ParseProfileOrAuto(vulkan_compatibility)) {
    case VulkanCompat::Profile::Vulkan13:
        return Vulkan13;
    case VulkanCompat::Profile::Vulkan12:
        return Vulkan12;
    case VulkanCompat::Profile::Vulkan11:
        return Vulkan11;
    default:
        return Auto;
    }
}

/// The current choice a stored value reads as, with no retired key around.
inline Choice ParseChoice(std::string_view text, bool direct3d11_available = Direct3D11Available) {
    return Migrate(text, {}, direct3d11_available);
}

enum class Backend { Vulkan, OpenGL, Direct3D11 };

inline const char* BackendName(Backend backend) {
    switch (backend) {
    case Backend::OpenGL:
        return "OpenGL";
    case Backend::Direct3D11:
        return "Direct3D 11 via ANGLE";
    default:
        return "Vulkan";
    }
}

struct Resolution {
    Backend backend;
    std::string fallback_reason; ///< empty unless Auto left Vulkan
};

/// Only Auto falls back, and only when no Vulkan level runs: a renderer or Vulkan level chosen by name starts or
/// fails as itself.
inline Resolution Resolve(Choice choice, bool vulkan_usable, std::string_view vulkan_problem) {
    if (choice == OpenGL) {
        return {Backend::OpenGL, {}};
    }
    if (choice == Direct3D11) {
        return {Backend::Direct3D11, {}};
    }
    if (choice == Auto && !vulkan_usable) {
        return {Backend::OpenGL, std::string{vulkan_problem}};
    }
    return {Backend::Vulkan, {}};
}

inline std::atomic<Backend> active_backend{Backend::Vulkan};

inline Backend Active() {
    return active_backend.load(std::memory_order_relaxed);
}

inline void SetActive(Backend backend) {
    active_backend.store(backend, std::memory_order_relaxed);
}

} // namespace DcpRenderer
