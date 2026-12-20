// SPDX-License-Identifier: GPL-2.0-or-later
// Bounded Issue #84 draw diagnostics: auto-enabled on Qualcomm (0x5143) or via DCP_ISSUE84_DIAG=1.
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <string>

namespace DcpIssue84Diag {

inline constexpr std::uint32_t kQualcommVendorId = 0x5143;
inline constexpr std::uint32_t kMaxEvents = 32;
// First use of each pipeline no category reports (TriFan sprites); own budget, so events stay free.
inline constexpr std::uint32_t kMaxPipelineSamples = 48;
inline constexpr std::uint32_t kMaxSampledAttribs = 4;
inline constexpr std::uint32_t kMaxPipelines = 512;
inline constexpr std::uint32_t kMaxSummaries = 5;
inline constexpr std::uint32_t kFirstSummaryFrame = 300;
inline constexpr std::uint64_t kFirstSummaryDraws = 100000;
inline constexpr std::uint32_t kNumPrimTypes = 24;
inline constexpr std::uint32_t kRectList = 17;
inline constexpr std::uint32_t kQuadList = 19;

enum class Hazard : std::uint8_t { None, Color, Depth };

enum class Category : std::uint8_t {
    ColorSnapshot,
    ColorFeedback,
    DepthFeedback,
    InterpFallbackGap,
    ProvokingLast,
    FlatBlendDraw,
    TessEmulated,
    PipelineFirstUse,
};

struct VertexAttrib {
    std::uint8_t data_format = 0;
    std::uint8_t num_format = 0;
    std::uint8_t elements = 0;
    std::uint16_t stride = 0;
};

struct DrawInfo {
    std::uint32_t frame = 0;
    std::uint32_t draw = 0;
    std::uint64_t vs_hash = 0;
    std::uint64_t ps_hash = 0;
    std::uint64_t pipeline_hash = 0;
    std::uint32_t prim_type = 0;
    std::uint32_t vertex_count = 0;
    std::uint32_t color_write_masks = 0; // 4 bits per color attachment (up to 8)
    std::uint32_t target_layout = 0;
    std::uint32_t sample_layout = 0;
    std::uint8_t num_render_targets = 0;
    std::uint8_t blend_enable_mask = 0;
    std::uint8_t blend_cb0_src = 0;
    std::uint8_t blend_cb0_dst = 0;
    std::uint8_t blend_cb0_op = 0;
    std::uint8_t depth_stencil_bits = 0; // bit0=z_test bit1=z_write bit2=stencil bit3=z_bounds
    std::uint8_t interp_flat = 0;
    std::uint8_t interp_smooth = 0;
    std::uint8_t interp_nopersp = 0;
    std::uint8_t interp_centroid_or_sample = 0;
    std::uint8_t interp_integer_fix = 0;
    std::uint8_t interp_flags = 0; // bit0=mov_non_p0 bit1=mixed_param bit2=pull_model
    Hazard hazard = Hazard::None;
    bool indexed = false;
    bool indirect = false;
    bool provoking_last = false;
    bool feedback_loop_supported = false;
    bool snapshot_used = false;
    bool first_use = false;
    bool fixed_vertex_input = false; // formats are part of the pipeline
    std::uint8_t quad_route = 0; // QuadListRoute::Route of the draw's pipeline
    std::uint8_t num_vertex_attribs = 0;
    std::array<VertexAttrib, kMaxSampledAttribs> vertex_attribs{};
    std::uint8_t ps_inputs = 0;
    std::uint8_t ps_flat_inputs = 0; // SPI_PS_INPUT_CNTL flat_shade
    std::uint8_t ps_textures = 0;
};

struct Event {
    Category category{};
    DrawInfo draw{};
};

inline bool ShouldEnable(std::uint32_t vendor_id, const char* env_value) {
    if (vendor_id == kQualcommVendorId) {
        return true;
    }
    return env_value && env_value[0] == '1' && env_value[1] == '\0';
}

inline const char* CategoryName(Category c) {
    switch (c) {
    case Category::ColorSnapshot:
        return "color-snapshot";
    case Category::ColorFeedback:
        return "color-feedback";
    case Category::DepthFeedback:
        return "depth-feedback";
    case Category::InterpFallbackGap:
        return "interp-fallback-gap";
    case Category::ProvokingLast:
        return "provoking-last";
    case Category::FlatBlendDraw:
        return "flat-blend-draw";
    case Category::TessEmulated:
        return "tess-rect-quad";
    case Category::PipelineFirstUse:
        return "pipeline";
    }
    return "unknown";
}

inline bool IsTessEmulated(std::uint32_t prim_type) {
    return prim_type == kRectList || prim_type == kQuadList;
}

inline const char* HazardName(Hazard h) {
    switch (h) {
    case Hazard::None:
        return "none";
    case Hazard::Color:
        return "color";
    case Hazard::Depth:
        return "depth";
    }
    return "none";
}

inline const char* LayoutName(std::uint32_t layout) {
    switch (layout) {
    case 0:
        return "Undefined";
    case 1:
        return "General";
    case 2:
        return "ColorAttachment";
    case 3:
        return "DepthStencilAttachment";
    case 4:
        return "DepthStencilReadOnly";
    case 5:
        return "ShaderReadOnly";
    case 6:
        return "TransferSrc";
    case 7:
        return "TransferDst";
    case 1000117000:
        return "DepthReadOnlyStencilAttachment";
    case 1000117001:
        return "DepthAttachmentStencilReadOnly";
    case 1000241000:
        return "DepthAttachment";
    case 1000241001:
        return "DepthReadOnly";
    case 1000339000:
        return "FeedbackLoop";
    default:
        return "Other";
    }
}

inline const char* TopologyName(std::uint32_t prim_type) {
    switch (prim_type) {
    case 1:
        return "PointList";
    case 2:
        return "LineList";
    case 3:
        return "LineStrip";
    case 4:
        return "TriList";
    case 5:
        return "TriFan";
    case 6:
        return "TriStrip";
    case 9:
        return "Patch";
    case 17:
        return "RectList";
    case 19:
        return "QuadList";
    case 20:
        return "QuadStrip";
    case 21:
        return "Polygon";
    default:
        return "Other";
    }
}

inline std::optional<Event> Classify(const DrawInfo& draw) {
    if (draw.snapshot_used) {
        return Event{Category::ColorSnapshot, draw};
    }
    if (draw.hazard == Hazard::Color) {
        return Event{Category::ColorFeedback, draw};
    }
    if (draw.hazard == Hazard::Depth) {
        return Event{Category::DepthFeedback, draw};
    }
    if (draw.interp_flags != 0) {
        return Event{Category::InterpFallbackGap, draw};
    }
    if (draw.provoking_last &&
        (draw.interp_flat > 0 || draw.prim_type == 5 || draw.prim_type == 6 ||
         draw.prim_type == 17 || draw.prim_type == 19)) {
        return Event{Category::ProvokingLast, draw};
    }
    if (draw.interp_flat > 0 && draw.blend_enable_mask != 0) {
        return Event{Category::FlatBlendDraw, draw};
    }
    if (IsTessEmulated(draw.prim_type)) {
        return Event{Category::TessEmulated, draw};
    }
    return std::nullopt;
}

inline std::uint64_t Signature(const Event& e) {
    std::uint64_t hash = 0xcbf29ce484222325ull;
    const auto mix = [&](std::uint64_t v) {
        hash ^= v;
        hash *= 0x100000001b3ull;
    };
    mix(std::uint64_t(e.category));
    mix(e.draw.vs_hash);
    mix(e.draw.ps_hash);
    mix(e.draw.prim_type);
    mix(e.draw.provoking_last);
    mix(e.draw.color_write_masks);
    mix(e.draw.blend_enable_mask);
    mix(e.draw.interp_flags);
    mix(std::uint64_t(e.draw.hazard));
    mix(e.draw.snapshot_used);
    mix(e.draw.target_layout);
    mix(e.draw.sample_layout);
    return hash;
}

inline std::string Format(const Event& e) {
    const auto& d = e.draw;
    char interp_flags_str[32];
    if (d.interp_flags == 0) {
        std::snprintf(interp_flags_str, sizeof(interp_flags_str), "none");
    } else {
        std::snprintf(interp_flags_str, sizeof(interp_flags_str), "%s%s%s",
                      (d.interp_flags & 1u) ? "P" : "", (d.interp_flags & 2u) ? "M" : "",
                      (d.interp_flags & 4u) ? "L" : "");
    }
    std::string vin;
    for (std::uint32_t i = 0; i < d.num_vertex_attribs && i < kMaxSampledAttribs; ++i) {
        const auto& a = d.vertex_attribs[i];
        char item[48];
        std::snprintf(item, sizeof(item), "%sd%u/n%u/e%u/s%u", vin.empty() ? "" : ",",
                      unsigned(a.data_format), unsigned(a.num_format), unsigned(a.elements),
                      unsigned(a.stride));
        vin += item;
    }
    if (d.num_vertex_attribs > kMaxSampledAttribs) {
        vin += ",+";
    }
    if (vin.empty()) {
        vin = "none";
    }
    char line[768];
    std::snprintf(
        line, sizeof(line),
        "Issue84 diag [%s] f=%u d=%u vs=%016llx ps=%016llx pipe=%016llx topo=%s idx=%u verts=%u "
        "prov=%s rts=%u wmask=%#x blend=%#x(%u/%u/%u) ds=%#x fb_ext=%s hazard=%s t_lay=%s "
        "s_lay=%s snap=%s interp=f%u/s%u/n%u/c%u flags=%s intfix=%u indirect=%u vin=%s "
        "ps_in=%u/flat%u tex=%u",
        CategoryName(e.category), d.frame, d.draw, static_cast<unsigned long long>(d.vs_hash),
        static_cast<unsigned long long>(d.ps_hash),
        static_cast<unsigned long long>(d.pipeline_hash), TopologyName(d.prim_type),
        d.indexed ? 1u : 0u, d.vertex_count, d.provoking_last ? "last" : "first",
        unsigned(d.num_render_targets), unsigned(d.color_write_masks),
        unsigned(d.blend_enable_mask), unsigned(d.blend_cb0_src), unsigned(d.blend_cb0_dst),
        unsigned(d.blend_cb0_op), unsigned(d.depth_stencil_bits),
        d.feedback_loop_supported ? "yes" : "no", HazardName(d.hazard),
        LayoutName(d.target_layout), LayoutName(d.sample_layout), d.snapshot_used ? "yes" : "no",
        unsigned(d.interp_flat), unsigned(d.interp_smooth), unsigned(d.interp_nopersp),
        unsigned(d.interp_centroid_or_sample), interp_flags_str, unsigned(d.interp_integer_fix),
        d.indirect ? 1u : 0u, vin.c_str(), unsigned(d.ps_inputs), unsigned(d.ps_flat_inputs),
        unsigned(d.ps_textures));
    return line;
}

struct ActiveInfo {
    std::uint32_t vendor_id = 0;
    std::uint32_t device_id = 0;
    bool dynamic_vertex_input = false;
    bool feedback_layout_only = false;
    bool provoking_per_pipeline = false;
    bool depth_bounds = false;
    bool tessellation = false;
    bool geometry = false;
    const char* quad_lists = "unknown";
};

inline std::string FormatActive(const ActiveInfo& a) {
    const auto yes = [](bool value) { return value ? "yes" : "no"; };
    char line[384];
    std::snprintf(line, sizeof(line),
                  "Issue84 diag: active vendor=%#06x device=%#x vertex_input=%s feedback_layout_only=%s "
                  "provoking_per_pipeline=%s depth_bounds=%s tessellation=%s geometry=%s "
                  "rect_lists=tessellation quad_lists=%s",
                  unsigned(a.vendor_id), unsigned(a.device_id), a.dynamic_vertex_input ? "dynamic" : "static",
                  yes(a.feedback_layout_only), yes(a.provoking_per_pipeline), yes(a.depth_bounds),
                  yes(a.tessellation), yes(a.geometry), a.quad_lists);
    return line;
}

struct Route {
    const char* interpolation = "unknown";
    bool static_pipeline_state = false;
    bool dynamic_vertex_input = false;
    bool feedback_loop = false;
    const char* quad_requested = "unknown";
    const char* quad_effective = "unknown";
};

struct Stats {
    std::uint64_t draws = 0;
    std::uint64_t indirect = 0;
    std::uint64_t indexed = 0;
    std::uint64_t classified = 0;
    std::uint64_t blended = 0;
    std::uint64_t tess = 0;
    std::uint64_t snapshot = 0;
    std::uint64_t hazard_color = 0;
    std::uint64_t hazard_depth = 0;
    std::uint64_t flat = 0;
    std::uint64_t driver_interp = 0;
    std::uint64_t centroid_or_sample = 0;
    std::uint64_t interp_gap = 0;
    std::uint64_t integer_fix = 0;
    std::uint64_t provoking_last = 0;
    std::uint64_t fixed_vertex_input = 0;
    std::array<std::uint64_t, 3> quad_direct{}; // direct quad list draws per QuadListRoute::Route
    std::uint64_t quad_indirect_fallback = 0;   // indirect ones the triangles route left on tessellation
    std::array<std::uint64_t, kNumPrimTypes> prims{};
    std::uint64_t prims_other = 0;
    std::uint32_t pipelines = 0;
    std::uint32_t tess_pipelines = 0;
    std::uint32_t fixed_vertex_input_pipelines = 0;
    bool pipelines_saturated = false;
    std::uint32_t depth_format_fallback = 0;
    std::uint32_t color_format_fallback = 0;
    std::uint32_t color_format_unsupported = 0;
};

inline std::string FormatSummary(std::uint32_t frame, const Stats& s, const Route& r,
                                 std::uint32_t events, std::uint32_t samples = 0) {
    std::string prims;
    for (std::uint32_t i = 0; i < kNumPrimTypes; ++i) {
        if (s.prims[i] == 0) {
            continue;
        }
        char item[48];
        const char* name = TopologyName(i);
        if (std::strcmp(name, "Other") == 0) {
            std::snprintf(item, sizeof(item), "%sP%u:%llu", prims.empty() ? "" : ",", unsigned(i),
                          static_cast<unsigned long long>(s.prims[i]));
        } else {
            std::snprintf(item, sizeof(item), "%s%s:%llu", prims.empty() ? "" : ",", name,
                          static_cast<unsigned long long>(s.prims[i]));
        }
        prims += item;
    }
    if (s.prims_other != 0) {
        char item[48];
        std::snprintf(item, sizeof(item), "%sother:%llu", prims.empty() ? "" : ",",
                      static_cast<unsigned long long>(s.prims_other));
        prims += item;
    }
    if (prims.empty()) {
        prims = "none";
    }
    const auto u = [](std::uint64_t v) { return static_cast<unsigned long long>(v); };
    char line[1536];
    std::snprintf(
        line, sizeof(line),
        "Issue84 summary f=%u draws=%llu direct=%llu indirect=%llu indexed=%llu classified=%llu "
        "unclassified=%llu events=%u prims=%s tess_draws=%llu tess_pipes=%u pipes=%u%s blend=%llu "
        "snap=%llu hazard=c%llu/d%llu prov_last=%llu interp=flat%llu/driver%llu/aux%llu gap=%llu "
        "intfix=%llu fmt_fallback_pipes=d%u/c%u/unsupported%u route=interp:%s,static_state:%s,"
        "vertex_input:%s,feedback_loop:%s samples=%u quad=requested:%s,effective:%s,"
        "direct:tess%llu/geom%llu/tri%llu,indirect_fallback:%llu fixed_vertex_input_draws=%llu "
        "fixed_vertex_input_pipes=%u",
        frame, u(s.draws), u(s.draws - s.indirect), u(s.indirect), u(s.indexed), u(s.classified),
        u(s.draws - s.classified), unsigned(events), prims.c_str(), u(s.tess),
        unsigned(s.tess_pipelines), unsigned(s.pipelines), s.pipelines_saturated ? "+" : "",
        u(s.blended), u(s.snapshot),
        u(s.hazard_color), u(s.hazard_depth), u(s.provoking_last), u(s.flat), u(s.driver_interp),
        u(s.centroid_or_sample), u(s.interp_gap), u(s.integer_fix),
        unsigned(s.depth_format_fallback), unsigned(s.color_format_fallback),
        unsigned(s.color_format_unsupported), r.interpolation, r.static_pipeline_state ? "yes" : "no",
        r.dynamic_vertex_input ? "dynamic" : "static", r.feedback_loop ? "yes" : "no",
        unsigned(samples), r.quad_requested, r.quad_effective, u(s.quad_direct[0]), u(s.quad_direct[1]),
        u(s.quad_direct[2]), u(s.quad_indirect_fallback), u(s.fixed_vertex_input),
        unsigned(s.fixed_vertex_input_pipelines));
    return line;
}

class Monitor {
public:
    void Init(std::uint32_t vendor_id, const char* env_override = nullptr) {
        const char* env = env_override ? env_override : std::getenv("DCP_ISSUE84_DIAG");
        active_ = ShouldEnable(vendor_id, env);
        emitted_ = 0;
        samples_ = 0;
        last_frame_ = 0;
        draw_in_frame_ = 0;
        stats_ = {};
        pipelines_ = {};
        summaries_ = 0;
        next_summary_frame_ = kFirstSummaryFrame;
        next_summary_draws_ = kFirstSummaryDraws;
    }

    void SetRoute(const Route& route) noexcept {
        route_ = route;
    }

    /// True the first time a pipeline is seen (bounded; later ones are counted as saturation).
    bool NotePipeline(std::uint64_t hash, bool tess, bool fixed_vertex_input = false) {
        if (hash == 0) {
            hash = 1;
        }
        std::uint32_t slot = static_cast<std::uint32_t>(hash % kMaxPipelines);
        for (std::uint32_t probe = 0; probe < kMaxPipelines; ++probe) {
            auto& entry = pipelines_[(slot + probe) % kMaxPipelines];
            if (entry == hash) {
                return false;
            }
            if (entry == 0) {
                entry = hash;
                ++stats_.pipelines;
                stats_.tess_pipelines += tess ? 1u : 0u;
                stats_.fixed_vertex_input_pipelines += fixed_vertex_input ? 1u : 0u;
                return true;
            }
        }
        stats_.pipelines_saturated = true;
        return false;
    }

    void NoteFormats(bool depth_fallback, bool color_fallback, bool color_unsupported) noexcept {
        stats_.depth_format_fallback += depth_fallback ? 1u : 0u;
        stats_.color_format_fallback += color_fallback ? 1u : 0u;
        stats_.color_format_unsupported += color_unsupported ? 1u : 0u;
    }

    /// Counts every draw, reports bounded unique events and periodic summaries.
    template <typename Emit>
    void Observe(const DrawInfo& draw, Emit&& emit) {
        if (!active_) {
            return;
        }
        Count(draw);
        if (const auto event = Classify(draw)) {
            ++stats_.classified;
            Report(*event, emit);
        } else if (draw.first_use) {
            ReportPipelineSample(draw, emit);
        }
        // Draw count as well as frames, so a summary appears even if the frame counter stalls.
        if (summaries_ < kMaxSummaries &&
            (draw.frame >= next_summary_frame_ || stats_.draws >= next_summary_draws_)) {
            ++summaries_;
            next_summary_frame_ = std::max(draw.frame, kFirstSummaryFrame) * 4u;
            next_summary_draws_ = std::max<std::uint64_t>(stats_.draws, kFirstSummaryDraws) * 4u;
            const std::string line =
                FormatSummary(draw.frame, stats_, route_, emitted_, samples_);
            emit(line.c_str());
        }
    }

    const Stats& GetStats() const noexcept {
        return stats_;
    }

    std::uint32_t Summaries() const noexcept {
        return summaries_;
    }

    bool Active() const noexcept {
        return active_ && emitted_ < kMaxEvents;
    }

    bool Enabled() const noexcept {
        return active_;
    }

    std::uint32_t NextDraw(std::uint32_t frame) noexcept {
        if (frame != last_frame_) {
            last_frame_ = frame;
            draw_in_frame_ = 0;
        }
        return ++draw_in_frame_;
    }

    template <typename Emit>
    bool Report(const Event& event, Emit&& emit) {
        if (!Active()) {
            return false;
        }
        const std::uint64_t sig = Signature(event);
        for (std::uint32_t i = 0; i < emitted_; ++i) {
            if (seen_[i] == sig) {
                return false;
            }
        }
        seen_[emitted_++] = sig;
        const std::string line = Format(event);
        emit(line.c_str());
        return true;
    }

    std::uint32_t Emitted() const noexcept {
        return emitted_;
    }

    template <typename Emit>
    bool ReportPipelineSample(const DrawInfo& draw, Emit&& emit) {
        if (!active_ || samples_ >= kMaxPipelineSamples) {
            return false;
        }
        ++samples_;
        const std::string line = Format(Event{Category::PipelineFirstUse, draw});
        emit(line.c_str());
        return true;
    }

    std::uint32_t PipelineSamples() const noexcept {
        return samples_;
    }

private:
    void Count(const DrawInfo& draw) noexcept {
        auto& s = stats_;
        ++s.draws;
        s.indirect += draw.indirect ? 1u : 0u;
        s.indexed += draw.indexed ? 1u : 0u;
        s.blended += draw.blend_enable_mask != 0 ? 1u : 0u;
        s.tess += IsTessEmulated(draw.prim_type) ? 1u : 0u;
        s.snapshot += draw.snapshot_used ? 1u : 0u;
        s.hazard_color += draw.hazard == Hazard::Color ? 1u : 0u;
        s.hazard_depth += draw.hazard == Hazard::Depth ? 1u : 0u;
        s.flat += draw.interp_flat != 0 ? 1u : 0u;
        s.driver_interp += (draw.interp_smooth | draw.interp_nopersp) != 0 ? 1u : 0u;
        s.centroid_or_sample += draw.interp_centroid_or_sample != 0 ? 1u : 0u;
        s.interp_gap += draw.interp_flags != 0 ? 1u : 0u;
        s.integer_fix += draw.interp_integer_fix != 0 ? 1u : 0u;
        s.provoking_last += draw.provoking_last ? 1u : 0u;
        s.fixed_vertex_input += draw.fixed_vertex_input ? 1u : 0u;
        if (draw.prim_type == kQuadList) {
            if (!draw.indirect && draw.quad_route < s.quad_direct.size()) {
                ++s.quad_direct[draw.quad_route];
            } else if (draw.indirect && draw.quad_route == 0 &&
                       std::strcmp(route_.quad_effective, "triangles") == 0) {
                ++s.quad_indirect_fallback;
            }
        }
        if (draw.prim_type < kNumPrimTypes) {
            ++s.prims[draw.prim_type];
        } else {
            ++s.prims_other;
        }
    }

    bool active_ = false;
    std::uint32_t emitted_ = 0;
    std::uint32_t samples_ = 0;
    std::uint32_t last_frame_ = 0;
    std::uint32_t draw_in_frame_ = 0;
    std::array<std::uint64_t, kMaxEvents> seen_{};
    Stats stats_{};
    Route route_{};
    std::array<std::uint64_t, kMaxPipelines> pipelines_{};
    std::uint32_t summaries_ = 0;
    std::uint32_t next_summary_frame_ = kFirstSummaryFrame;
    std::uint64_t next_summary_draws_ = kFirstSummaryDraws;
};

} // namespace DcpIssue84Diag
