// SPDX-License-Identifier: GPL-2.0-or-later
// How guest quad lists reach Vulkan. Tessellation patches are the default; the geometry route, the desktop OpenGL
// renderer's expansion, and the indexed triangles route are only taken when DCP_QUAD_LIST_ROUTE asks for them.
#pragma once

#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace Vulkan::QuadListRoute {

inline constexpr const char* kVariable = "DCP_QUAD_LIST_ROUTE";

enum class Route : std::uint8_t {
    Tessellation,
    Geometry,
    Triangles,
};

inline Route Parse(const char* value) {
    if (value && std::strcmp(value, "geometry") == 0) {
        return Route::Geometry;
    }
    if (value && std::strcmp(value, "triangles") == 0) {
        return Route::Triangles;
    }
    return Route::Tessellation;
}

inline Route Requested() {
    static const Route route = Parse(std::getenv(kVariable));
    return route;
}

/// The DCP_QUAD_LIST_ROUTE value of a route.
inline const char* Key(Route route) {
    switch (route) {
    case Route::Geometry:
        return "geometry";
    case Route::Triangles:
        return "triangles";
    default:
        return "tessellation";
    }
}

inline const char* Name(Route route) {
    switch (route) {
    case Route::Geometry:
        return "geometry (DCP_QUAD_LIST_ROUTE)";
    case Route::Triangles:
        return "triangles (DCP_QUAD_LIST_ROUTE, indirect draws stay on tessellation)";
    default:
        return "tessellation";
    }
}

/// The route a device can take: without geometry shaders a geometry request stays on tessellation.
inline Route Effective(Route route, bool geometry_supported) {
    return route == Route::Geometry && !geometry_supported ? Route::Tessellation : route;
}

/// Guest tessellation or geometry stages keep their own pipeline; only vertex-shader quad lists
/// are expanded by the generated geometry shader.
inline bool UsesGeometry(Route route, bool quad_list, bool vertex_stage_only,
                         bool geometry_supported) {
    return route == Route::Geometry && quad_list && vertex_stage_only && geometry_supported;
}

/// Indices of indirect draws are known only to the GPU, so those keep the tessellation route.
inline bool UsesTriangles(Route route, bool quad_list, bool vertex_stage_only, bool indirect) {
    return route == Route::Triangles && quad_list && vertex_stage_only && !indirect;
}

/// The geometry route draws quads as four-vertex line-adjacency primitives, so restart follows
/// the list rules instead of the patch rules.
inline bool PrimitiveRestart(bool requested, bool list, bool patch, bool list_restart_supported,
                             bool patch_restart_supported) {
    return requested && (list_restart_supported || !list) && (patch_restart_supported || !patch);
}

/// Six indices per complete quad; a trailing partial quad draws nothing, as on the GPU.
inline std::uint64_t TriangleIndexCount(std::uint32_t vertices) {
    return std::uint64_t{vertices / 4} * 6;
}

/// The conversion writes into the stream buffer; a draw above this keeps nothing rather than wrapping it.
inline constexpr std::uint64_t kMaxTriangleIndices = std::uint64_t{6} << 20;

using Order = std::array<std::uint8_t, 6>;

/// Both triangles keep the quad's winding, and each one's provoking vertex is the quad's (v0 first, v3 last), the
/// vertex the geometry route gives flat inputs. host_last: the pipeline itself provokes with the last vertex.
inline Order TriangleOrder(bool provoking_last, bool host_last) {
    if (!provoking_last) {
        return {0, 1, 2, 0, 2, 3};
    }
    return host_last ? Order{0, 1, 3, 1, 2, 3} : Order{3, 0, 1, 3, 1, 2};
}

/// Expands guest quad indices to triangle indices. A restart index drops the quad being assembled. Returns the
/// indices written (at most TriangleIndexCount(count)).
template <typename Index>
std::uint32_t EmitTriangles(const Order& order, const void* source, std::uint32_t count, bool restart,
                            std::uint32_t restart_index, std::uint32_t* out) {
    const auto* bytes = static_cast<const std::uint8_t*>(source);
    const Index restart_value = static_cast<Index>(restart_index);
    std::uint32_t quad[4];
    std::uint32_t filled = 0;
    std::uint32_t written = 0;
    for (std::uint32_t i = 0; i < count; ++i) {
        Index index;
        std::memcpy(&index, bytes + std::size_t{i} * sizeof(Index), sizeof(Index));
        if (restart && index == restart_value) {
            filled = 0;
            continue;
        }
        quad[filled++] = index;
        if (filled == 4) {
            for (const std::uint8_t corner : order) {
                out[written++] = quad[corner];
            }
            filled = 0;
        }
    }
    return written;
}

/// Non-indexed draws: the guest's vertices in order.
inline std::uint32_t EmitSequentialTriangles(const Order& order, std::uint32_t count, std::uint32_t* out) {
    std::uint32_t written = 0;
    for (std::uint32_t first = 0; count - first >= 4; first += 4) {
        for (const std::uint8_t corner : order) {
            out[written++] = first + corner;
        }
    }
    return written;
}

} // namespace Vulkan::QuadListRoute
