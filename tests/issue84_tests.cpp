// Focused Issue #84 regression tests (Qualcomm Adreno X2-45 profile):
// feedback-loop snapshot fallback, provoking-vertex pass breaks, static pipeline key audit,
// cache version invalidation, vertex input route, and bounded diagnostics.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "dcp_issue84_diag.h"
#include "video_core/pipeline_cache_policy.h"
#include "video_core/renderer_vulkan/vk_gpu_compat.h"
#include "video_core/renderer_vulkan/vk_quad_list_route.h"

namespace {

int g_failures = 0;

#define CHECK(cond)                                                      \
    do {                                                                 \
        if (!(cond)) {                                                   \
            std::printf("FAIL line %d: %s\n", __LINE__, #cond);          \
            ++g_failures;                                                \
        }                                                                \
    } while (0)

using namespace Vulkan::GpuCompat;

Capabilities AdrenoX2_45() {
    return {
        .vendor_id = 0x5143,
        .nvidia_proprietary = false,
        .amd_explicit_vertex_parameter = false,
        .fragment_shader_barycentric = false,
        .dynamic_state3 = false,
        .dynamic_state3_color_write_mask = false,
        .depth_bounds = true,
        .vertex_input_dynamic_state = true,
        .feedback_loop = false,
        .mixed_depth_samples = false,
        .mixed_any_samples = false,
        .provoking_vertex = true,
    };
}

Capabilities ModernNvidia() {
    return {
        .vendor_id = 0x10de,
        .nvidia_proprietary = true,
        .fragment_shader_barycentric = true,
        .dynamic_state3 = true,
        .dynamic_state3_color_write_mask = true,
        .depth_bounds = true,
        .vertex_input_dynamic_state = true,
        .feedback_loop = true,
        .mixed_depth_samples = true,
        .provoking_vertex = true,
    };
}

Capabilities Amd() {
    return {
        .vendor_id = 0x1002,
        .amd_explicit_vertex_parameter = true,
        .dynamic_state3 = true,
        .dynamic_state3_color_write_mask = true,
        .depth_bounds = true,
        .vertex_input_dynamic_state = true,
        .feedback_loop = true,
        .mixed_depth_samples = true,
        .mixed_any_samples = true,
        .provoking_vertex = true,
    };
}

std::string ReadSource(const char* path) {
    std::ifstream file(std::string(DCP_SOURCE_DIR) + "/" + path, std::ios::binary);
    std::ostringstream text;
    text << file.rdbuf();
    return text.str();
}

bool Contains(const std::string& text, const char* needle) {
    return text.find(needle) != std::string::npos;
}

void TestFeedbackLoopFallbackRouting() {
    const auto adreno = ChoosePipelineState(AdrenoX2_45());
    const auto nvidia = ChoosePipelineState(ModernNvidia());
    const auto amd = ChoosePipelineState(Amd());

    CHECK(!adreno.feedback_loop);
    CHECK(nvidia.feedback_loop);
    CHECK(amd.feedback_loop);

    // Supported extension route keeps the fast feedback-loop layout unchanged.
    CHECK(ChooseTargetSampleAction(nvidia, true, false, false, false) ==
          TargetSampleAction::FeedbackLoopLayout);
    CHECK(ChooseTargetSampleAction(amd, true, false, false, false) ==
          TargetSampleAction::FeedbackLoopLayout);
    CHECK(UsesFeedbackLoopAttachment(nvidia, true, false));
    CHECK(UsesFeedbackLoopAttachment(amd, true, false));

    // Unsupported extension route snapshots same-target color draws instead of using General layout.
    CHECK(ChooseTargetSampleAction(adreno, true, false, false, false) ==
          TargetSampleAction::SnapshotCopy);
    CHECK(!UsesFeedbackLoopAttachment(adreno, true, true));

    // Unrelated sampled texture takes normal read-only layout on all GPUs.
    CHECK(ChooseTargetSampleAction(adreno, false, false, false, false) ==
          TargetSampleAction::NormalSample);
    CHECK(ChooseTargetSampleAction(nvidia, false, false, false, false) ==
          TargetSampleAction::NormalSample);

    // Storage image bindings (written) always stay in General layout and are never snapshotted.
    CHECK(ChooseTargetSampleAction(adreno, false, true, false, false) ==
          TargetSampleAction::StorageGeneral);
    CHECK(ChooseTargetSampleAction(adreno, true, true, false, false) ==
          TargetSampleAction::StorageGeneral);
    CHECK(ChooseTargetSampleAction(adreno, false, false, true, false) ==
          TargetSampleAction::StorageGeneral);
    CHECK(ChooseTargetSampleAction(adreno, true, false, true, false) ==
          TargetSampleAction::StorageGeneral);

    // Depth images are handled by depth layout logic, never color snapshot.
    CHECK(ChooseTargetSampleAction(adreno, true, false, false, true) ==
          TargetSampleAction::NormalSample);
    CHECK(ChooseTargetSampleAction(nvidia, true, false, false, true) ==
          TargetSampleAction::NormalSample);

    // Next draw state restoration: once binding resets, target is normal attachment and normal sample.
    CHECK(!UsesFeedbackLoopAttachment(adreno, false, false));
    CHECK(ChooseTargetSampleAction(adreno, false, false, false, false) ==
          TargetSampleAction::NormalSample);
}

void TestProvokingVertexPassBreak() {
    // Per-pipeline supported: no render pass break needed.
    CHECK(!NeedsProvokingVertexPassBreak(true, true, true, false, true));
    CHECK(!NeedsProvokingVertexPassBreak(true, true, true, true, false));

    // Per-pipeline unsupported: break pass only when active rendering switches mode.
    CHECK(NeedsProvokingVertexPassBreak(true, false, true, false, true));
    CHECK(NeedsProvokingVertexPassBreak(true, false, true, true, false));
    CHECK(!NeedsProvokingVertexPassBreak(true, false, true, false, false));
    CHECK(!NeedsProvokingVertexPassBreak(true, false, true, true, true));
    CHECK(!NeedsProvokingVertexPassBreak(true, false, false, false, true));

    // Extension unavailable: never breaks.
    CHECK(!NeedsProvokingVertexPassBreak(false, false, true, false, true));
}

void TestStaticPipelineKeyAudit() {
    const std::string key_h =
        ReadSource("gpu/shadps4/video_core/renderer_vulkan/vk_graphics_pipeline.h");
    const std::string pipe_cpp =
        ReadSource("gpu/shadps4/video_core/renderer_vulkan/vk_graphics_pipeline.cpp");
    const std::string cache_cpp =
        ReadSource("gpu/shadps4/video_core/renderer_vulkan/vk_pipeline_cache.cpp");

    // Verify memcmp equality and XXH3 hashing over the entire GraphicsPipelineKey struct.
    CHECK(Contains(key_h, "std::memcmp(this, &key, sizeof(key)) == 0"));
    CHECK(Contains(key_h, "XXH3_64bits(&key, sizeof(key))"));
    CHECK(Contains(cache_cpp, "std::memset(&sel.graphics_key, 0, sizeof(GraphicsPipelineKey));"));

    // Verify every static state under the Adreno X2-45 profile is keyed, populated, and consumed.
    const char* key_fields[] = {
        "stage_hashes",       "patch_control_points", "num_color_attachments",
        "color_buffers",      "blend_controls",       "write_masks",
        "cb_shader_mask",     "logic_op",             "num_samples",
        "depth_samples",      "color_samples",        "mrt_mask",
        "z_format",           "stencil_format",       "depth_clamp_enable",
        "prim_type",          "polygon_mode",         "clip_space",
        "provoking_vtx_last", "depth_clip_enable",    "quad_list_geometry",
        "quad_list_triangles",
    };
    for (const char* field : key_fields) {
        CHECK(Contains(key_h, field));
    }

    // Static color write mask and static depth-stencil struct on !dynamic_state3.
    CHECK(Contains(cache_cpp, "key.write_masks[cb] ="));
    CHECK(Contains(pipe_cpp, "state_route.dynamic_color_write_mask\n                    ? vk::ColorComponentFlagBits::eR"));
    CHECK(Contains(pipe_cpp, ": key.write_masks[i],"));
    CHECK(Contains(pipe_cpp, ".pDepthStencilState =\n            (state_route.static_depth_stencil_state || !eds1) ? &depth_stencil_info : nullptr"));

    // Provoking vertex First/Last mapping and per-pipeline property query.
    CHECK(Contains(cache_cpp, "key.provoking_vtx_last = regs.polygon_control.provoking_vtx_last;"));
    CHECK(Contains(pipe_cpp, "key.provoking_vtx_last == AmdGpu::ProvokingVtxLast::First"));
    CHECK(Contains(pipe_cpp, "? vk::ProvokingVertexModeEXT::eFirstVertex"));
    CHECK(Contains(pipe_cpp, ": vk::ProvokingVertexModeEXT::eLastVertex"));
}

void TestRasterizerAndInstanceWiring() {
    const std::string raster =
        ReadSource("gpu/shadps4/video_core/renderer_vulkan/vk_rasterizer.cpp");
    const std::string instance =
        ReadSource("gpu/shadps4/video_core/renderer_vulkan/vk_instance.cpp");
    const std::string image_h = ReadSource("gpu/shadps4/video_core/texture_cache/image.h");

    CHECK(Contains(image_h, "u32 sampled_snapshot : 1;"));
    CHECK(Contains(raster, "GpuCompat::ChooseTargetSampleAction("));
    CHECK(Contains(raster, "TargetSampleAction::SnapshotCopy"));
    CHECK(Contains(raster, "feedback_snapshots->Capture(image, image_id, desc.view_info)"));
    CHECK(Contains(raster, "image.binding.sampled_snapshot = 1u;"));
    CHECK(Contains(raster, "GpuCompat::UsesFeedbackLoopAttachment(state_route, image->binding.is_bound,"));
    CHECK(Contains(raster, "GpuCompat::NeedsProvokingVertexPassBreak("));
    CHECK(Contains(raster, "ReportIssue84Diag(pipeline, is_indexed,"));
    CHECK(Contains(instance, "PhysicalDeviceProvokingVertexPropertiesEXT"));
    CHECK(Contains(instance, "provoking_vertex_mode_per_pipeline"));
    CHECK(Contains(instance, "attachment_feedback_loop_layout_only = true;"));
}

void TestCacheVersionInvalidation() {
    using namespace PipelineCachePolicy;
    const StoreIdentity v141{
        .vendor_id = 0x5143,
        .device_id = 0x1234,
        .driver_id = 10,
        .shader_binary_version = 8u,
        .shader_meta_version = 7u,
        .pipeline_key_version = 5u,
    };
    // v1.5.0 to v1.6.1 stored aux tessellation shaders that truncate gl_TessCoord.
    const StoreIdentity v161{
        .vendor_id = 0x5143,
        .device_id = 0x1234,
        .driver_id = 10,
        .shader_binary_version = 8u,
        .shader_meta_version = 8u,
        .pipeline_key_version = 6u,
    };
    // v1.7.0 keys lack the static dynamic-state fields of devices without extended_dynamic_state.
    const StoreIdentity v170{
        .vendor_id = 0x5143,
        .device_id = 0x1234,
        .driver_id = 10,
        .shader_binary_version = 8u,
        .shader_meta_version = 8u,
        .pipeline_key_version = 7u,
    };
    // 2.0.0 aux patch shaders drop the clip distance slot of the emulated clip path.
    const StoreIdentity v200{
        .vendor_id = 0x5143,
        .device_id = 0x1234,
        .driver_id = 10,
        .shader_binary_version = 9u,
        .shader_meta_version = 8u,
        .pipeline_key_version = 8u,
    };
    // 2.0.x float min/max/med3/clamp were not NaN-safe and keys had no quad list triangles route.
    const StoreIdentity v20x{
        .vendor_id = 0x5143,
        .device_id = 0x1234,
        .driver_id = 10,
        .shader_binary_version = 9u,
        .shader_meta_version = 8u,
        .pipeline_key_version = 9u,
    };
    const StoreIdentity current{
        .vendor_id = 0x5143,
        .device_id = 0x1234,
        .driver_id = 10,
        .shader_binary_version = 10u,
        .shader_meta_version = 8u,
        .pipeline_key_version = 10u,
    };
    const auto old_blob = EncodeStoreIdentity(v141);
    const auto cur_blob = EncodeStoreIdentity(current);
    CHECK(CheckStore(old_blob, current) == StoreVerdict::Incompatible);
    CHECK(CheckStore(EncodeStoreIdentity(v161), current) == StoreVerdict::Incompatible);
    CHECK(CheckStore(EncodeStoreIdentity(v170), current) == StoreVerdict::Incompatible);
    CHECK(CheckStore(EncodeStoreIdentity(v200), current) == StoreVerdict::Incompatible);
    CHECK(CheckStore(EncodeStoreIdentity(v20x), current) == StoreVerdict::Incompatible);
    CHECK(CheckStore(cur_blob, current) == StoreVerdict::Reuse);
    const std::string serialization =
        ReadSource("gpu/shadps4/video_core/renderer_vulkan/vk_pipeline_serialization.cpp");
    CHECK(Contains(serialization, "PipelineKeyVersion = 10u;"));
    CHECK(Contains(serialization, "ShaderBinaryVersion = 10u;"));
}

void TestDiagnostics() {
    using namespace DcpIssue84Diag;

    // Auto-enabled only for Qualcomm (0x5143), opt-in via DCP_ISSUE84_DIAG=1 elsewhere.
    CHECK(ShouldEnable(0x5143, nullptr));
    CHECK(ShouldEnable(0x5143, "0"));
    CHECK(!ShouldEnable(0x10de, nullptr));
    CHECK(!ShouldEnable(0x1002, "0"));
    CHECK(!ShouldEnable(0x8086, ""));
    CHECK(ShouldEnable(0x10de, "1"));
    CHECK(ShouldEnable(0x1002, "1"));

    // Ordinary smooth non-hazard draw produces no event.
    DrawInfo normal{};
    normal.vs_hash = 0x1111;
    normal.ps_hash = 0x2222;
    normal.prim_type = 4; // TriList
    normal.num_render_targets = 1;
    normal.interp_smooth = 2;
    CHECK(!Classify(normal).has_value());

    // Color snapshot draw classifies as ColorSnapshot and formats all required markers.
    DrawInfo snap = normal;
    snap.frame = 42;
    snap.draw = 7;
    snap.pipeline_hash = 0xdeadbeefcafebabeULL;
    snap.indexed = true;
    snap.vertex_count = 6;
    snap.provoking_last = true;
    snap.color_write_masks = 0xf;
    snap.blend_enable_mask = 1;
    snap.blend_cb0_src = 4;
    snap.blend_cb0_dst = 5;
    snap.blend_cb0_op = 0;
    snap.depth_stencil_bits = 3;
    snap.target_layout = 2; // ColorAttachment
    snap.sample_layout = 5; // ShaderReadOnly
    snap.snapshot_used = true;
    snap.interp_flat = 1;
    const auto snap_event = Classify(snap);
    CHECK(snap_event.has_value() && snap_event->category == Category::ColorSnapshot);
    const std::string line = Format(*snap_event);
    CHECK(Contains(line, "Issue84 diag [color-snapshot]"));
    CHECK(Contains(line, "f=42 d=7"));
    CHECK(Contains(line, "vs=0000000000001111 ps=0000000000002222"));
    CHECK(Contains(line, "pipe=deadbeefcafebabe"));
    CHECK(Contains(line, "topo=TriList idx=1 verts=6"));
    CHECK(Contains(line, "prov=last"));
    CHECK(Contains(line, "wmask=0xf"));
    CHECK(Contains(line, "fb_ext=no hazard=none t_lay=ColorAttachment s_lay=ShaderReadOnly snap=yes"));
    CHECK(Contains(line, "interp=f1/s2/n0/c0 flags=none intfix=0"));
    CHECK(!Contains(line, "C:\\"));
    CHECK(!Contains(line, "/home/"));

    // Depth feedback, fallback interpolation gap, provoking-last, and flat-blend classifications.
    DrawInfo depth = normal;
    depth.hazard = Hazard::Depth;
    CHECK(Classify(depth)->category == Category::DepthFeedback);

    DrawInfo interp_gap = normal;
    interp_gap.interp_flags = 1u; // mov_non_p0
    CHECK(Classify(interp_gap)->category == Category::InterpFallbackGap);
    CHECK(Contains(Format(*Classify(interp_gap)), "flags=P"));

    DrawInfo prov = normal;
    prov.provoking_last = true;
    prov.prim_type = 6; // TriStrip
    CHECK(Classify(prov)->category == Category::ProvokingLast);

    DrawInfo flat_blend = normal;
    flat_blend.interp_flat = 1;
    flat_blend.blend_enable_mask = 1;
    CHECK(Classify(flat_blend)->category == Category::FlatBlendDraw);

    // Monitor deduplication and kMaxEvents cap.
    Monitor mon;
    mon.Init(0x5143, "");
    CHECK(mon.Active());
    std::vector<std::string> lines;
    const auto sink = [&](const char* s) { lines.emplace_back(s); };
    CHECK(mon.Report(*snap_event, sink));
    CHECK(!mon.Report(*snap_event, sink)); // duplicate suppressed
    CHECK(lines.size() == 1);

    for (std::uint32_t i = 0; i < kMaxEvents + 10; ++i) {
        DrawInfo d = flat_blend;
        d.ps_hash = 0x10000 + i;
        if (const auto ev = Classify(d)) {
            mon.Report(*ev, sink);
        }
    }
    CHECK(mon.Emitted() == kMaxEvents);
    CHECK(lines.size() == kMaxEvents);
    CHECK(!mon.Active());
}

void TestTessEmulatedDraws() {
    using namespace DcpIssue84Diag;
    DrawInfo rect{};
    rect.prim_type = kRectList;
    rect.interp_smooth = 1;
    CHECK(Classify(rect).has_value() && Classify(rect)->category == Category::TessEmulated);
    DrawInfo quad = rect;
    quad.prim_type = kQuadList;
    CHECK(Classify(quad)->category == Category::TessEmulated);
    CHECK(Contains(Format(*Classify(quad)), "Issue84 diag [tess-rect-quad]"));
    CHECK(Contains(Format(*Classify(quad)), "topo=QuadList"));
    DrawInfo fan = rect;
    fan.prim_type = 5;
    CHECK(!Classify(fan).has_value());

    // The v1.5.0 log had no line at all: ordinary draws must still reach a summary.
    Monitor mon;
    mon.Init(kQualcommVendorId, "");
    mon.SetRoute({.interpolation = "fallback",
                  .static_pipeline_state = true,
                  .dynamic_vertex_input = true,
                  .feedback_loop = false});
    std::vector<std::string> lines;
    const auto sink = [&](const char* s) { lines.emplace_back(s); };
    CHECK(mon.NotePipeline(0xabcull, false));
    CHECK(!mon.NotePipeline(0xabcull, false));
    CHECK(mon.NotePipeline(0xdefull, true));
    mon.NoteFormats(true, false, false);
    for (std::uint32_t frame = 1; frame < kFirstSummaryFrame; ++frame) {
        fan.frame = frame;
        mon.Observe(fan, sink);
    }
    CHECK(lines.empty());
    quad.frame = kFirstSummaryFrame;
    quad.indirect = true;
    mon.Observe(quad, sink);
    CHECK(lines.size() == 2);
    CHECK(Contains(lines[0], "Issue84 diag [tess-rect-quad]"));
    CHECK(Contains(lines[0], "indirect=1"));
    const std::string& summary = lines[1];
    CHECK(Contains(summary, "Issue84 summary f=300 draws=300 direct=299 indirect=1"));
    CHECK(Contains(summary, "classified=1 unclassified=299 events=1"));
    CHECK(Contains(summary, "prims=TriFan:299,QuadList:1"));
    CHECK(Contains(summary, "tess_draws=1 tess_pipes=1 pipes=2 "));
    CHECK(Contains(summary, "interp=flat0/driver300/aux0"));
    CHECK(Contains(summary, "fmt_fallback_pipes=d1/c0/unsupported0"));
    CHECK(Contains(summary, "route=interp:fallback,static_state:yes,vertex_input:dynamic,feedback_loop:no"));
    CHECK(mon.GetStats().draws == 300);

    // Counting continues after the event cap; summaries are bounded and spaced out.
    for (std::uint32_t i = 0; i < kMaxEvents + 4; ++i) {
        DrawInfo d = quad;
        d.ps_hash = 0x9000 + i;
        d.frame = kFirstSummaryFrame + 1;
        mon.Observe(d, sink);
    }
    CHECK(mon.Emitted() == kMaxEvents);
    CHECK(mon.GetStats().tess == kMaxEvents + 5);
    std::uint32_t frame = kFirstSummaryFrame;
    for (int i = 0; i < 12; ++i) {
        frame *= 4;
        fan.frame = frame;
        mon.Observe(fan, sink);
    }
    CHECK(mon.Summaries() == kMaxSummaries);
    std::uint32_t summaries = 0;
    for (const auto& line : lines) {
        summaries += Contains(line, "Issue84 summary") ? 1u : 0u;
    }
    CHECK(summaries == kMaxSummaries);

    // A stalled frame counter still produces a summary from the draw count.
    Monitor stalled;
    stalled.Init(kQualcommVendorId, "");
    std::vector<std::string> stalled_lines;
    DrawInfo zero = fan;
    zero.frame = 0;
    for (std::uint64_t i = 0; i < kFirstSummaryDraws; ++i) {
        stalled.Observe(zero, [&](const char* s) { stalled_lines.emplace_back(s); });
    }
    CHECK(stalled_lines.size() == 1 && Contains(stalled_lines[0], "Issue84 summary f=0 draws=100000"));

    // Disabled elsewhere: nothing counted, nothing printed.
    Monitor off;
    off.Init(0x10de, "");
    off.Observe(quad, sink);
    CHECK(off.GetStats().draws == 0);
}

// Direct quad draws are counted per route; indirect ones the triangles route cannot expand are counted apart.
void TestQuadRouteCounters() {
    using namespace DcpIssue84Diag;
    Monitor mon;
    mon.Init(kQualcommVendorId, "");
    mon.SetRoute({.interpolation = "fallback", .quad_requested = "triangles", .quad_effective = "triangles"});
    const auto sink = [](const char*) {};
    DrawInfo quad{};
    quad.prim_type = kQuadList;
    for (const std::uint8_t route : {0, 1, 2, 2}) {
        quad.quad_route = route;
        mon.Observe(quad, sink);
    }
    quad.indirect = true;
    quad.quad_route = 0;
    mon.Observe(quad, sink);
    quad.prim_type = 5;
    mon.Observe(quad, sink);
    CHECK(mon.GetStats().quad_direct[0] == 1 && mon.GetStats().quad_direct[1] == 1 &&
          mon.GetStats().quad_direct[2] == 2 && mon.GetStats().quad_indirect_fallback == 1);
    const std::string summary = FormatSummary(300, mon.GetStats(), {.quad_requested = "triangles",
                                                                    .quad_effective = "triangles"}, 0);
    CHECK(Contains(summary, "quad=requested:triangles,effective:triangles,direct:tess1/geom1/tri2,indirect_fallback:1"));

    const std::string raster =
        ReadSource("gpu/shadps4/video_core/renderer_vulkan/vk_rasterizer.cpp");
    CHECK(Contains(raster, ".quad_requested = QuadListRoute::Key(QuadListRoute::Requested()),"));
    CHECK(Contains(raster, "info.quad_route = static_cast<u8>(key.quad_list_triangles"));
}

void TestTessellationCornerSelection() {
    const std::string aux =
        ReadSource("gpu/shadps4/shader_recompiler/backend/spirv/emit_spirv_quad_rect.cpp");
    CHECK(Contains(aux, "OpFOrdGreaterThan(bool_id, coord, half)"));
    CHECK(!Contains(aux, "OpConvertFToS(int_id, tess_coord"));

    const std::string raster =
        ReadSource("gpu/shadps4/video_core/renderer_vulkan/vk_rasterizer.cpp");
    CHECK(Contains(raster, "if (issue84_diag.Enabled()) {\n        ReportIssue84Diag(pipeline, is_indexed, regs.num_indices, false);"));
    CHECK(Contains(raster, "if (issue84_diag.Enabled()) {\n        ReportIssue84Diag(pipeline, is_indexed, 0, true);"));
    CHECK(Contains(raster, "issue84_diag.Observe(info,"));
    CHECK(Contains(raster, "issue84_diag.NotePipeline(info.pipeline_hash,"));
    CHECK(Contains(raster, "issue84_diag.SetRoute("));
}

// DCP-PGWAAY: AYN Odin3 Portal (Adreno 830, system driver 512.800.72). Its log had 53843 TriFan draws
// counted as unclassified and never sampled; the first use of each such pipeline is now reported.
void TestPipelineFirstUseSamples() {
    using namespace DcpIssue84Diag;
    Monitor mon;
    mon.Init(kQualcommVendorId, "");
    mon.SetRoute({.interpolation = "fallback",
                  .static_pipeline_state = true,
                  .dynamic_vertex_input = true,
                  .feedback_loop = false});
    std::vector<std::string> lines;
    const auto sink = [&](const char* s) { lines.emplace_back(s); };

    DrawInfo sprite{};
    sprite.prim_type = 5;
    sprite.indexed = true;
    sprite.vertex_count = 4;
    sprite.vs_hash = 0x0a17e81aull;
    sprite.ps_hash = 0xec957f1dull;
    sprite.pipeline_hash = 0x1234ull;
    sprite.blend_enable_mask = 1;
    sprite.blend_cb0_src = 4;
    sprite.blend_cb0_dst = 5;
    sprite.interp_smooth = 2;
    sprite.num_vertex_attribs = 3;
    sprite.vertex_attribs[0] = {.data_format = 13, .num_format = 7, .elements = 3, .stride = 24};
    sprite.vertex_attribs[1] = {.data_format = 10, .num_format = 0, .elements = 4, .stride = 24};
    sprite.vertex_attribs[2] = {.data_format = 5, .num_format = 7, .elements = 2, .stride = 24};
    sprite.ps_inputs = 2;
    sprite.ps_textures = 1;
    CHECK(!Classify(sprite).has_value());

    sprite.first_use = mon.NotePipeline(sprite.pipeline_hash, false);
    CHECK(sprite.first_use);
    sprite.frame = 10;
    mon.Observe(sprite, sink);
    CHECK(lines.size() == 1);
    CHECK(Contains(lines[0], "Issue84 diag [pipeline] f=10"));
    CHECK(Contains(lines[0], "topo=TriFan idx=1 verts=4"));
    CHECK(Contains(lines[0], "blend=0x1(4/5/0)"));
    CHECK(Contains(lines[0], "interp=f0/s2/n0/c0"));
    CHECK(Contains(lines[0], "vin=d13/n7/e3/s24,d10/n0/e4/s24,d5/n7/e2/s24"));
    CHECK(Contains(lines[0], "ps_in=2/flat0 tex=1"));
    CHECK(mon.Emitted() == 0);
    CHECK(mon.GetStats().classified == 0);

    // Later draws of the same pipeline are counted only.
    sprite.first_use = mon.NotePipeline(sprite.pipeline_hash, false);
    CHECK(!sprite.first_use);
    mon.Observe(sprite, sink);
    CHECK(lines.size() == 1);

    // A classified draw keeps its category even on first use: no duplicate sample line.
    DrawInfo fade{};
    fade.prim_type = kQuadList;
    fade.pipeline_hash = 0x3881f7bcull;
    fade.first_use = mon.NotePipeline(fade.pipeline_hash, true);
    fade.ps_inputs = 1;
    fade.ps_flat_inputs = 1;
    mon.Observe(fade, sink);
    CHECK(lines.size() == 2 && Contains(lines[1], "Issue84 diag [tess-rect-quad]"));
    CHECK(Contains(lines[1], "vin=none ps_in=1/flat1 tex=0"));
    CHECK(mon.PipelineSamples() == 1 && mon.Emitted() == 1);

    // The sample budget is bounded and independent of the event budget.
    for (std::uint32_t i = 0; i < kMaxPipelineSamples + 8; ++i) {
        DrawInfo d = sprite;
        d.pipeline_hash = 0x20000ull + i;
        d.first_use = mon.NotePipeline(d.pipeline_hash, false);
        mon.Observe(d, sink);
    }
    CHECK(mon.PipelineSamples() == kMaxPipelineSamples);
    CHECK(mon.Emitted() == 1 && mon.Active());
    std::uint32_t samples = 0;
    for (const auto& line : lines) {
        samples += Contains(line, "Issue84 diag [pipeline]") ? 1u : 0u;
    }
    CHECK(samples == kMaxPipelineSamples);

    DrawInfo many = sprite;
    many.num_vertex_attribs = kMaxSampledAttribs + 2;
    CHECK(Contains(Format(Event{Category::PipelineFirstUse, many}), "d0/n0/e0/s0,+ ps_in="));

    sprite.first_use = false;
    sprite.frame = kFirstSummaryFrame;
    mon.Observe(sprite, sink);
    CHECK(Contains(lines.back(), "Issue84 summary f=300"));
    CHECK(Contains(lines.back(), "feedback_loop:no samples=48"));

    const std::string raster =
        ReadSource("gpu/shadps4/video_core/renderer_vulkan/vk_rasterizer.cpp");
    CHECK(Contains(raster, "info.first_use = issue84_diag.NotePipeline(info.pipeline_hash,"));
    CHECK(Contains(raster, "FillIssue84PipelineSample(pipeline, info);"));
    CHECK(Contains(raster, "regs.ps_inputs[i].flat_shade"));
}

} // namespace

// DCP-PGWAAY: clip distance emulation shifts the vertex parameters one location up and passes
// the distances in location 0; the generated patch and geometry stages forward that layout.
void TestGeneratedStagesForwardClipDistances() {
    const std::string aux =
        ReadSource("gpu/shadps4/shader_recompiler/backend/spirv/emit_spirv_quad_rect.cpp");
    CHECK(Contains(aux, "const u32 shift = fs_info.clip_distance_emulation ? 1U : 0U;"));
    CHECK(Contains(aux, "slots.push_back({0U, false});"));
    CHECK(Contains(aux, "slots.push_back({input.param_index + shift, bool(input.is_flat)});"));
    CHECK(!Contains(aux, "spv::Decoration::Location, input.param_index);"));

    const std::string context =
        ReadSource("gpu/shadps4/shader_recompiler/backend/spirv/spirv_emit_context.cpp");
    CHECK(Contains(context, "DefineOutput(F32[num_components], i + (needs_clip_distance_emulation ? 1 : 0))"));
    CHECK(Contains(context, "clip_distances = Id{DefineOutput(F32[MaxEmulatedClipDistances], 0)};"));

    // The discard fragment shader and the quad geometry shader are kept with the patch stages,
    // so a pipeline preloaded from the cache never compiles an empty module.
    const std::string serialization =
        ReadSource("gpu/shadps4/video_core/renderer_vulkan/vk_graphics_pipeline_key.cpp");
    CHECK(Contains(serialization, "sdata.Write(tes);\n    sdata.Write(fragment);\n    sdata.Write(geometry);"));
    CHECK(Contains(serialization, "sdata.Read(tes);\n    sdata.Read(fragment);\n    sdata.Read(geometry);"));
}

// DCP-PGWAAY: the experimental geometry route for quad lists is chosen only by name, and restart
// then follows the list rules of its line-adjacency topology.
void TestQuadListRoute() {
    using namespace Vulkan::QuadListRoute;
    CHECK(Parse(nullptr) == Route::Tessellation);
    CHECK(Parse("") == Route::Tessellation);
    CHECK(Parse("tessellation") == Route::Tessellation);
    CHECK(Parse("Geometry") == Route::Tessellation);
    CHECK(Parse("geometry ") == Route::Tessellation);
    CHECK(Parse("1") == Route::Tessellation);
    CHECK(Parse("geometry") == Route::Geometry);
    CHECK(Parse("triangles") == Route::Triangles);
    CHECK(Parse("Triangles") == Route::Tessellation);
    CHECK(std::strcmp(Name(Route::Tessellation), "tessellation") == 0);
    CHECK(Effective(Route::Geometry, false) == Route::Tessellation);
    CHECK(Effective(Route::Geometry, true) == Route::Geometry);
    CHECK(Effective(Route::Triangles, false) == Route::Triangles);

    CHECK(UsesTriangles(Route::Triangles, true, true, false));
    CHECK(!UsesTriangles(Route::Tessellation, true, true, false));
    CHECK(!UsesTriangles(Route::Geometry, true, true, false));
    CHECK(!UsesTriangles(Route::Triangles, false, true, false)); // RectList and other primitives keep their route
    CHECK(!UsesTriangles(Route::Triangles, true, false, false)); // guest tessellation or geometry stages
    CHECK(!UsesTriangles(Route::Triangles, true, true, true));   // indirect draws stay on tessellation
    CHECK(!UsesGeometry(Route::Triangles, true, true, true));

    CHECK(UsesGeometry(Route::Geometry, true, true, true));
    CHECK(!UsesGeometry(Route::Tessellation, true, true, true));
    CHECK(!UsesGeometry(Route::Geometry, false, true, true));
    CHECK(!UsesGeometry(Route::Geometry, true, false, true));
    CHECK(!UsesGeometry(Route::Geometry, true, true, false));

    // Quad list restart without patch-list restart support: dropped on tessellation, kept on the
    // geometry route when list restart is supported.
    CHECK(!PrimitiveRestart(true, false, true, true, false));
    CHECK(PrimitiveRestart(true, true, false, true, false));
    CHECK(!PrimitiveRestart(true, true, false, false, true));
    CHECK(!PrimitiveRestart(false, true, false, true, true));

    const std::string cache_cpp =
        ReadSource("gpu/shadps4/video_core/renderer_vulkan/vk_pipeline_cache.cpp");
    CHECK(Contains(cache_cpp, "key.quad_list_geometry = QuadListRoute::UsesGeometry(\n        QuadListRoute::Requested(),"));
    CHECK(Contains(cache_cpp, "regs.stage_enable.raw == AmdGpu::ShaderStageEnable::VgtStages::Vs,"));
    CHECK(Contains(cache_cpp, "instance.IsGeometryStageSupported());"));
    CHECK(Contains(cache_cpp, "(regs.primitive_type == AmdGpu::PrimitiveType::QuadList && !geometry &&\n                               !triangles)"));
    CHECK(Contains(cache_cpp, "key.quad_list_triangles = QuadListRoute::UsesTriangles(\n        QuadListRoute::Requested(),"));
    CHECK(Contains(cache_cpp, "sel.draw_indirect_params.indirect);"));
    CHECK(Contains(cache_cpp, "(regs.enable_primitive_restart & 1) != 0 && !triangles, is_list, is_patch,"));

    const std::string pipe_cpp =
        ReadSource("gpu/shadps4/video_core/renderer_vulkan/vk_graphics_pipeline.cpp");
    CHECK(Contains(pipe_cpp, "return key.quad_list_geometry ? vk::PrimitiveTopology::eLineListWithAdjacency"));
    CHECK(Contains(pipe_cpp, "if (key.quad_list_triangles) {\n        return vk::PrimitiveTopology::eTriangleList;"));
    CHECK(Contains(pipe_cpp, "key.prim_type == AmdGpu::PrimitiveType::QuadList &&\n                              !key.quad_list_geometry && !key.quad_list_triangles;"));
    CHECK(Contains(pipe_cpp, "} else if (key.quad_list_geometry) {"));
    CHECK(Contains(pipe_cpp, "EmitQuadListGeometryShader(\n                fs_info, key.provoking_vtx_last == AmdGpu::ProvokingVtxLast::Last,"));
    CHECK(Contains(pipe_cpp, ": mask_geometry_module);"));

    const std::string aux =
        ReadSource("gpu/shadps4/shader_recompiler/backend/spirv/emit_spirv_quad_rect.cpp");
    CHECK(Contains(aux, "for (const s32 corner : {0, 1, 3, 2}) {"));
    CHECK(Contains(aux, "const s32 provoking = provoking_last ? 3 : 0;"));
    CHECK(Contains(aux, "AddExecutionMode(main, spv::ExecutionMode::InputLinesAdjacency);"));

    const std::string raster =
        ReadSource("gpu/shadps4/video_core/renderer_vulkan/vk_rasterizer.cpp");
    CHECK(Contains(raster, "UpdatePrimitiveState(is_indexed, pipeline->GetGraphicsKey());"));
    CHECK(Contains(raster, "(regs.enable_primitive_restart & 1) != 0 && !quad_list_triangles,"));
    CHECK(Contains(raster, "num_indices = ResolveQuadListTriangles(pipeline, is_indexed, index_offset);"));
    CHECK(Contains(raster, "draw_inputs = {pipeline, draw_prepared, index_offset, is_indexed && !quad_triangles, true, false};"));
    CHECK(Contains(raster, "if (!memory->IsValidGpuMapping(address, bytes)) {"));
    CHECK(Contains(raster, "if (buffer_cache.IsRegionGpuModified(address, bytes)) {"));
    CHECK(Contains(raster, "index_bind = {stream.Handle(), offset, vk::IndexType::eUint32};"));
    CHECK(Contains(raster, ".indirect = true"));
    CHECK(Contains(raster, "Quad lists: %s route requested, using %s\\n"));
    CHECK(Contains(raster, ".quad_lists = QuadListRoute::Name(QuadListRoute::Effective("));

    const std::string boot = ReadSource("android/native/game_boot.c");
    CHECK(Contains(boot, "*route = strcmp(value, \"geometry\") == 0 ? \"geometry\" : strcmp(value, \"triangles\") == 0 ? \"triangles\" : NULL;"));
    CHECK(Contains(boot, "setenv(\"DCP_QUAD_LIST_ROUTE\", quad_list_route, 1);"));
    CHECK(Contains(boot, "unsetenv(\"DCP_QUAD_LIST_ROUTE\");"));
}

void TestQuadListTriangleConversion() {
    using namespace Vulkan::QuadListRoute;
    using Out = std::vector<std::uint32_t>;
    const auto emit16 = [](const Order& order, const std::vector<std::uint16_t>& in, bool restart, std::uint32_t restart_index) {
        Out out(TriangleIndexCount(static_cast<std::uint32_t>(in.size())) + 1, 0xDEADu);
        out.resize(EmitTriangles<std::uint16_t>(order, in.data(), static_cast<std::uint32_t>(in.size()), restart,
                                                restart_index, out.data()));
        return out;
    };
    const auto emit32 = [](const Order& order, const std::vector<std::uint32_t>& in, bool restart, std::uint32_t restart_index) {
        Out out(TriangleIndexCount(static_cast<std::uint32_t>(in.size())) + 1, 0xDEADu);
        out.resize(EmitTriangles<std::uint32_t>(order, in.data(), static_cast<std::uint32_t>(in.size()), restart,
                                                restart_index, out.data()));
        return out;
    };

    // Each triangle starts (first provoking) or ends (last provoking) on the quad's provoking vertex, and both keep
    // the quad's winding v0 -> v1 -> v2 -> v3.
    const Order first = TriangleOrder(false, false), last_host = TriangleOrder(true, true),
                last_emulated = TriangleOrder(true, false);
    CHECK((first == Order{0, 1, 2, 0, 2, 3}));
    CHECK(first == TriangleOrder(false, true));
    CHECK((last_host == Order{0, 1, 3, 1, 2, 3}));
    CHECK((last_emulated == Order{3, 0, 1, 3, 1, 2}));
    CHECK(first[0] == 0 && first[3] == 0 && last_host[2] == 3 && last_host[5] == 3 && last_emulated[0] == 3 &&
          last_emulated[3] == 3);
    const auto winding = [](const Order& order, int tri) {
        const int a = order[tri * 3], b = order[tri * 3 + 1], c = order[tri * 3 + 2];
        return ((b - a + 4) % 4 < (c - a + 4) % 4); // corners advance around the quad
    };
    for (const Order& order : {first, last_host, last_emulated}) {
        CHECK(winding(order, 0) && winding(order, 1));
    }

    CHECK(TriangleIndexCount(0) == 0 && TriangleIndexCount(3) == 0 && TriangleIndexCount(4) == 6 &&
          TriangleIndexCount(9) == 12);
    CHECK(TriangleIndexCount(0xFFFFFFFFu) == std::uint64_t{0x3FFFFFFFu} * 6); // no 32-bit wrap
    CHECK(TriangleIndexCount(0xFFFFFFFFu) > kMaxTriangleIndices);

    CHECK((emit16(first, {10, 11, 12, 13}, false, 0) == Out{10, 11, 12, 10, 12, 13}));
    CHECK((emit32(first, {70000, 70001, 70002, 70003}, false, 0) == Out{70000, 70001, 70002, 70000, 70002, 70003}));
    CHECK((emit16(last_host, {4, 5, 6, 7, 8, 9, 10, 11}, false, 0) == Out{4, 5, 7, 5, 6, 7, 8, 9, 11, 9, 10, 11}));
    CHECK((emit16(first, {1, 2, 3, 4, 5, 6}, false, 0) == Out{1, 2, 3, 1, 3, 4})); // trailing partial quad dropped
    CHECK((emit16(first, {1, 2}, false, 0)).empty());

    // A restart index ends the quad being assembled; the next quad starts after it.
    CHECK((emit16(first, {1, 2, 0xFFFF, 3, 4, 5, 6}, true, 0xFFFF) == Out{3, 4, 5, 3, 5, 6}));
    CHECK((emit32(first, {1, 2, 3, 4, 0xFFFFFFFFu, 5, 6, 7, 8}, true, 0xFFFFFFFFu) ==
           Out{1, 2, 3, 1, 3, 4, 5, 6, 7, 5, 7, 8}));
    CHECK((emit16(first, {1, 2, 0xFFFF, 3}, false, 0xFFFF) == Out{1, 2, 0xFFFF, 1, 0xFFFF, 3})); // restart off
    CHECK((emit16(first, {0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF}, true, 0xFFFF)).empty());

    // Unaligned index data (an index offset into a byte buffer) reads correctly.
    std::vector<std::uint8_t> bytes(1 + 4 * sizeof(std::uint16_t));
    const std::uint16_t raw[4] = {20, 21, 22, 23};
    std::memcpy(bytes.data() + 1, raw, sizeof(raw));
    Out unaligned(6);
    CHECK(EmitTriangles<std::uint16_t>(first, bytes.data() + 1, 4, false, 0, unaligned.data()) == 6);
    CHECK((unaligned == Out{20, 21, 22, 20, 22, 23}));

    Out sequential(12, 0xDEADu);
    CHECK(EmitSequentialTriangles(first, 11, sequential.data()) == 12);
    CHECK((sequential == Out{0, 1, 2, 0, 2, 3, 4, 5, 6, 4, 6, 7}));
    Out none(1, 0xDEADu);
    CHECK(EmitSequentialTriangles(first, 3, none.data()) == 0 && none[0] == 0xDEADu);
    CHECK(EmitSequentialTriangles(first, 0, none.data()) == 0);
}

// The behaviour is in tests/vertex_input_tests.cpp: these only keep the renderer on those functions.
void TestVertexInputRouteWiring() {
    const std::string folder = "gpu/shadps4/video_core/renderer_vulkan/";
    const std::string instance = ReadSource((folder + "vk_instance.cpp").c_str());
    const std::string pipeline = ReadSource((folder + "vk_graphics_pipeline.cpp").c_str());
    const std::string cache = ReadSource((folder + "vk_pipeline_cache.cpp").c_str());
    const std::string store = ReadSource((folder + "vk_pipeline_serialization.cpp").c_str());
    const std::string raster = ReadSource((folder + "vk_rasterizer.cpp").c_str());

    // Chosen from the device before the cache folder is named and the device is created.
    const auto chosen = instance.find("vertex_input_choice = VertexInputRoute::Choose(");
    const auto named = instance.find("Storage::DataBase::SetNamespace(");
    const auto created = instance.find("if (!CreateDevice())");
    CHECK(chosen != std::string::npos && chosen < named && named < created);
    CHECK(Contains(instance, "VertexInputRoute::CacheSuffix(vertex_input_choice));"));
    CHECK(Contains(instance, "!vertex_input_choice.fixed &&\n        (modern || reported.vertex_input_dynamic.vertexInputDynamicState) &&\n        add_extension("));
    CHECK(Contains(cache, "VertexInputRoute::WriteKey(") && Contains(cache, "!VertexInputRoute::MatchesKey("));
    CHECK(Contains(pipeline, "VertexInputRoute::DescribeFixedInputs("));
    const auto blocking = store.find("!VertexInputRoute::StoredInputsFit(sel.fetch_shader");
    const auto background = store.find("!VertexInputRoute::StoredInputsFit(vertex->fetch");
    CHECK(blocking != std::string::npos && background != std::string::npos);
    CHECK(Contains(raster, "VertexInputRoute::SetLayout(cmdbuf") && Contains(raster, "VertexInputRoute::BindStreams(cmdbuf"));
}

void TestVertexInputCounter() {
    using namespace DcpIssue84Diag;
    Monitor mon;
    mon.Init(kQualcommVendorId, "");
    const auto sink = [](const char*) {};
    DrawInfo draw{};
    draw.prim_type = kQuadList;
    mon.Observe(draw, sink);
    draw.fixed_vertex_input = true;
    mon.Observe(draw, sink);
    mon.Observe(draw, sink);
    CHECK(mon.NotePipeline(1, true, true) && !mon.NotePipeline(1, true, true) && mon.NotePipeline(2, true, false));
    CHECK(mon.GetStats().fixed_vertex_input == 2 && mon.GetStats().fixed_vertex_input_pipelines == 1);
    const std::string summary = FormatSummary(300, mon.GetStats(), {}, 0);
    CHECK(Contains(summary, "vertex_input:static") && Contains(summary, " fixed_vertex_input_draws=2"));
    CHECK(Contains(summary, " fixed_vertex_input_pipes=1"));
}

int main() {
    TestFeedbackLoopFallbackRouting();
    TestProvokingVertexPassBreak();
    TestStaticPipelineKeyAudit();
    TestRasterizerAndInstanceWiring();
    TestCacheVersionInvalidation();
    TestDiagnostics();
    TestTessEmulatedDraws();
    TestQuadRouteCounters();
    TestTessellationCornerSelection();
    TestPipelineFirstUseSamples();
    TestGeneratedStagesForwardClipDistances();
    TestQuadListRoute();
    TestQuadListTriangleConversion();
    TestVertexInputRouteWiring();
    TestVertexInputCounter();
    if (g_failures) {
        std::printf("issue #84 tests: %d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("issue #84 tests: all passed\n");
    return 0;
}
