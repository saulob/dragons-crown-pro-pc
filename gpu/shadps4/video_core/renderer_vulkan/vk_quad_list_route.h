// SPDX-License-Identifier: GPL-2.0-or-later
// How guest quad lists reach Vulkan. Tessellation patches are the default; the geometry route,
// the desktop OpenGL renderer's expansion, is only taken when DCP_QUAD_LIST_ROUTE asks for it.
#pragma once

#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace Vulkan::QuadListRoute {

inline constexpr const char* kVariable = "DCP_QUAD_LIST_ROUTE";

enum class Route : std::uint8_t {
    Tessellation,
    Geometry,
};

inline Route Parse(const char* value) {
    return value && std::strcmp(value, "geometry") == 0 ? Route::Geometry : Route::Tessellation;
}

inline Route Requested() {
    static const Route route = Parse(std::getenv(kVariable));
    return route;
}

inline const char* Name(Route route) {
    return route == Route::Geometry ? "geometry (DCP_QUAD_LIST_ROUTE)" : "tessellation";
}

/// Guest tessellation or geometry stages keep their own pipeline; only vertex-shader quad lists
/// are expanded by the generated geometry shader.
inline bool UsesGeometry(Route route, bool quad_list, bool vertex_stage_only,
                         bool geometry_supported) {
    return route == Route::Geometry && quad_list && vertex_stage_only && geometry_supported;
}

/// The geometry route draws quads as four-vertex line-adjacency primitives, so restart follows
/// the list rules instead of the patch rules.
inline bool PrimitiveRestart(bool requested, bool list, bool patch, bool list_restart_supported,
                             bool patch_restart_supported) {
    return requested && (list_restart_supported || !list) && (patch_restart_supported || !patch);
}

} // namespace Vulkan::QuadListRoute
