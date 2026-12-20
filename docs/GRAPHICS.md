# Graphics

## Correctness fixes

Three fixes made Dragon's Crown Pro render correctly. All three are code, not settings: neither `dcp.ini`, the launcher
nor the environment can undo them (`tests/launcher_tests.cpp` checks this).

| Symptom | Cause | Fix |
|---|---|---|
| Ghost rectangles over the opening movie and the title smoke, a missing glyph (`Cre te save data?`) | Draw-preparation workers read a vertex stream's V# from guest memory before the command stream had written it | `Rasterizer::ResolveVertexBuffers` re-reads every V# on the GPU thread and uses prepared inputs only when they are identical; the workers are off (`vk_draw_prep.cpp`) |
| ATLUS logo and fairies flickering | Draws skipped while their new graphics pipeline compiled asynchronously | `PipelineCache::AsyncCompilation()` is always false: a new pipeline is built before its draw |

Also fixed: the GPU command thread stays at most one frame ahead of the GPU (`Presenter::PrepareFrame`), and the VideoOut
vblank is a steady 60 Hz with no frame limit, the game's own pacing (the Frame rate setting never changes it; its
native frames are extra draws of the render thread, see docs/LAUNCHER.md). The log always has a frame rate,
frame pacing and presentation summary every 5 seconds, with no variable to set.

The first one was found with window captures and frame-difference measurements on the title screen: disabling the workers
alone removed the rectangles, while the Vulkan recording thread, the draw pipeline and the present thread did not change
them. The same worker code exists in the other ports of this lineage (docs/REFERENCES.md).

## Vulkan compatibility

One Vulkan renderer serves three levels, chosen with the **Renderer** setting (`renderer` in `dcp.ini`: `vulkan13`,
`vulkan12`, `vulkan11`, or `auto`, which takes the highest level the selected card supports and OpenGL only when no level
runs). A level chosen by name is used as is: when the card lacks something, Play stops with what is missing, and nothing
switches to another level or renderer. The decision is made once, before the device is created
(`gpu/shim/dcp_vulkan_compat.h`, shared by the launcher probe and the renderer).

| Profile | Device | Instead of Vulkan 1.3 core | Status |
|---|---|---|---|
| Vulkan 1.3 | Vulkan 1.3, `VK_KHR_push_descriptor` | (the original renderer, unchanged) | supported |
| Vulkan 1.2 | Vulkan 1.2; `VK_EXT_extended_dynamic_state`, `VK_EXT_extended_dynamic_state2`, `VK_EXT_shader_demote_to_helper_invocation`; features `timelineSemaphore`, `bufferDeviceAddress`, `separateDepthStencilLayouts`, `uniformBufferStandardLayout`, `samplerMirrorClampToEdge`, `drawIndirectCount`, `shaderDrawParameters`, sparse buffers on the graphics queue | `VK_KHR_dynamic_rendering`, else render passes; `VK_KHR_synchronization2`, else 1.0 barriers; push descriptors, else descriptor sets; `VK_KHR_maintenance4`, else a probe buffer; SPIR-V 1.5 | experimental |
| Vulkan 1.1 | Vulkan 1.1; the 1.2 list as extensions: `VK_KHR_timeline_semaphore`, `VK_KHR_buffer_device_address`, `VK_KHR_create_renderpass2`, `VK_KHR_separate_depth_stencil_layouts`, `VK_KHR_uniform_buffer_standard_layout`, `VK_KHR_sampler_mirror_clamp_to_edge`, `VK_KHR_draw_indirect_count`, `VK_KHR_spirv_1_4`, `VK_KHR_shader_float_controls` | as 1.2 (dynamic rendering also needs `VK_KHR_depth_stencil_resolve`); SPIR-V 1.4 | experimental |

Every profile also needs `VK_KHR_swapchain`, `VK_EXT_robustness2` (`robustBufferAccess2`, `robustImageAccess2`,
`nullDescriptor`) and `VK_EXT_vertex_attribute_divisor` (`vertexAttributeInstanceRateDivisor`). The 1.2 and 1.1 profiles
are verified headless on a modern GPU with the fallbacks forced (below), not yet on a GPU that is really limited to them:
reporting Vulkan 1.1 or 1.2 is not enough for a card to run the game. Missing features the shaders assume
(`shaderInt8`, `shaderInt16`, `shaderInt64`, 8- and 16-bit storage, `scalarBlockLayout` for 96-bit textures) are
logged as warnings on every profile.

How the fallbacks work (`renderer_vulkan/vk_compat_device.cpp`, installed only on 1.2 and 1.1): promoted commands point at
their extension entry points; without dynamic rendering, `vkCmdBeginRendering` begins a cached single-subpass render
pass (layouts kept, load and store operations as given, an aspect the rendering leaves out loaded and stored back) with a
framebuffer destroyed with its image views, and pipelines get a compatible pass; without synchronization2 each barrier
becomes `vkCmdPipelineBarrier` calls, one per stage pair, with copy/blit/clear stages as transfer and unknown 64-bit
flags widened, never dropped; without push descriptors the host passes' pushes allocate from per-command-buffer pools
reset when that command buffer begins again (its earlier work is then finished), and the game's pipelines use their
descriptor heap. Host shaders exist as a Vulkan 1.3 and a Vulkan 1.1 build (`<NAME>_COMPAT`). The shader and pipeline
cache of 1.2 and 1.1 lives in `user\cache\<serial>-vk12` or `-vk11`; the 1.3 cache keeps its folder.

The Float32 denorm flushing warning some drivers log on a cold shader cache is the driver's own answer
(`shaderDenormFlushToZeroFloat32` false, on the RTX 4070 with every level, 1.3 included), not a missing structure.

The log shows the requested choice (`Renderer: selected <choice>, active <backend>`, `Renderer: Vulkan level requested ...`),
then the decision (`GPU: Vulkan compatibility: requested ..., loader ..., instance ..., device ...` and
`profile=... rendering=... sync=... descriptors=... spirv=... compat_extensions=[...]`), the launcher log a line per card
(`vulkan probe card N api=... auto=... vulkan13=... vulkan12=... vulkan11=...`). A report about an older card is most
useful with the game log of one start on Auto.

For development only, never saved: `DCP_VULKAN_PROFILE=vulkan12` (or `vulkan11`, `vulkan13`, `auto`) replaces the
Vulkan level the Renderer setting names (with Renderer on OpenGL or Direct3D 11 it has no effect) and caps the instance to that version, and `DCP_VULKAN_FALLBACKS=render_pass,legacy_sync,descriptor_sets` (or `all`)
forces those fallbacks on the 1.2 and 1.1 profiles even where the extension exists. `tests/vulkan_compat_gpu_tests.cpp`
runs the fallbacks headless on the machine's GPU; `tools/test.ps1 -VulkanCompatibility` runs it with the other suites.

### Rect and quad lists

Vulkan has no rect or quad list, and the game uses both: an effect sprite drawn through an offscreen group first clears
its rectangle with a quad list, and screen copies use rect lists. The renderer draws them as patches through generated
tessellation shaders (`shader_recompiler/backend/spirv/emit_spirv_quad_rect.cpp`): the control shader completes a
rectangle's fourth corner, and the evaluation shader gives each corner of the quad domain its control point. It picks
that point by comparing `gl_TessCoord` with 0.5. The upstream code truncated it, so a tessellator that puts a corner at
0.99999 instead of 1.0 selected the wrong point, and one of the quad's two triangles collapsed. A clear then covered half
its rectangle, and the rest kept the previous effect. The generated shaders are stored in the pipeline cache, so the
change raised the pipeline key version, and caches from earlier versions are rebuilt once. OpenGL and Direct3D 11
complete these lists in a geometry or vertex stage and never use tessellation. `tests/vulkan_compat_gpu_tests.cpp`
draws a quad list and a rect list through the generated shaders on the machine's GPU and checks every pixel and corner.
On a GPU whose corners are exact, the comparison gives the same result as truncation. That this was the flashing
triangles of Issue #84 (Qualcomm Adreno X2-45) is not yet confirmed on that hardware.

When a GPU needs clip distance emulation (NVIDIA's own driver, or a driver without `shaderClipDistance`), the vertex
shader passes the distances in location 0 and its other outputs one location up. The generated shaders now forward that
layout; before, they forwarded the outputs at their original locations and dropped the distances. The fragment shader
that only discards (a draw with clip distances and no pixel shader) is now also kept in the pipeline cache, which used to
reload it empty. Both changes raised the pipeline key version, so pipeline caches are rebuilt once.

`DCP_QUAD_LIST_ROUTE=geometry` (on Android, `quad_list_route = geometry` in the game's `dcp.ini`) is an experimental
route for diagnosing Issue #84: quad lists drawn by a vertex shader alone become four-vertex primitives that a generated
geometry shader turns into the two triangles the OpenGL renderer draws (corners 0, 1, 3, 2). Indices, primitive restart,
instancing and vertex offsets stay as the guest gave them, and a flat input takes the quad's provoking vertex (first or
last) on both triangles. It is off by default and needs geometry shaders; without them, and for rect lists, tessellation
stays. The `Issue84 diag: active` line names the route in `quad_lists=`. The GPU tests draw quads with four vertex
colours, a four-region texture, a translucent colour, perspective, flat inputs, an index buffer and emulated clip
distances through both routes, and check every pixel of both triangles. A pass on a desktop GPU or a software renderer
does not show how a Qualcomm driver behaves.

`DCP_QUAD_LIST_ROUTE=triangles` (on Android, `quad_list_route = triangles`, the launcher's **Quad Rendering** →
**Indexed Triangles (Experimental)**) is a second experimental route that needs no extra shader stage: the renderer
converts each quad's four indices (or vertices) into six 32-bit indices in the stream buffer and draws a triangle list.
Each triangle keeps the quad's winding and ends or starts on the quad's provoking vertex, the vertex the geometry route
gives flat inputs: first provoking `0,1,2 / 0,2,3`; last provoking `0,1,3 / 1,2,3` when the pipeline provokes with the
last vertex, `3,0,1 / 3,1,2` otherwise. The diagonal (0-2 when provoking first) differs from the geometry route's (1-3),
which only changes how a non-parallelogram quad interpolates. A restart index drops the quad being assembled, a trailing
partial quad draws nothing, 16-bit and 32-bit indices are read without alignment assumptions, and indices the GPU wrote
are read back first. Indirect quad draws (their count is only known to the GPU), guest tessellation or geometry stages,
and rect lists keep tessellation. A draw whose indices are outside mapped GPU memory, above 6M converted indices, or
without stream buffer space draws nothing and logs `Quad lists: triangles route skipped a draw` (at most eight times).
The pipeline key carries the route, so pipelines of different routes are never shared.

### Vertex input on Adreno X2-45

The renderer normally sets each draw's vertex formats and strides with `VK_EXT_vertex_input_dynamic_state`. In the
Issue #84 screenshots (Windows, Adreno X2-45, driver 512.879), a full-screen overlay with a constant 8-bit vertex colour
shows a colour that rises linearly from 0 to saturation inside one triangle, with a slope that points to a vertex value
far above 1.0. The cause is not proven:

- **Likely**: the vertex is read with another draw's format. An 8-bit integer divided by 255 cannot exceed 1.0 when it is
  loaded with its own format, and yuzu found this extension broken on other Qualcomm drivers.
- **Possible**: the value is loaded correctly and damaged later, between the driver's tessellation stages, in
  interpolation or in the fragment shader. The bound above says nothing about those stages.
  `DCP_QUAD_LIST_ROUTE=triangles` takes tessellation out.
- **Unlikely**: blending, a feedback loop, old target contents or a missing barrier. One constant-colour translucent draw
  does not turn them into a linear ramp that follows the triangle, and the log had no snapshot or feedback hazard. They
  are not excluded.

With Qualcomm's own Windows driver on that GPU, the renderer therefore leaves the extension off and puts formats and
strides in each pipeline, the path it already had for drivers without the extension. Such pipelines use their own cache
folder (suffix `-svi`). Every other GPU and driver, Android included, keeps dynamic vertex input. The log says which one
is used and why in `GPU: vertex input static|dynamic (...)`, with the vendor, device and driver ids.
`DCP_VERTEX_INPUT=static` or `dynamic` forces one for a comparison; `dynamic` cannot turn on an extension the driver
lacks, and any other value is ignored and named in that line. A pipeline from disk is used only when its vertex formats
and strides agree with its key and with the vertex input in use. Pipelines that cannot be created are logged as
`Pipeline creation: failure N (...)`, at most eight times, and bug reports keep those lines.

The GPU tests draw the overlay's state (patches from a quad list, 8-bit integer colour, source alpha blending) among
triangle fans with other formats and strides, for 32 frames and across a reload of the driver's pipeline cache, with
every vertex input mode the device has, and compare each pixel with a computed one. They use equivalent shaders, not the
game's, and show the driver's defect only on an affected driver. That this ends the flashing on the X2-45 is not yet
confirmed on that hardware.

The shader recompiler follows GCN for float NaN inputs (shadPS4 #5257): `V_MIN/MAX_F32`, `V_MIN3/MAX3_F32` return the
operand that is not NaN (SPIR-V `NMin`/`NMax`), `V_MED3_F32` is `V_MIN3_F32` when an input is NaN, and the clamp output
modifier turns NaN into 0 when the shader's `DX10_CLAMP` bit is set (otherwise it stays `FClamp`). Unordered compares
(`V_CMP_N*`) are true for NaN, and `V_MAC_LEGACY_F32` / `V_MAD_LEGACY_F32` use the DX9 rule that 0 times anything is 0.
The OpenGL and Direct3D 11 renderers emit the same rules in GLSL. These raised the shader binary and pipeline key
versions, so Vulkan shader and pipeline caches are rebuilt once. Shaders do not declare `SignedZeroInfNanPreserve`, so a
driver may still fold NaN handling away; the GPU tests check the generated instructions against GCN results per operand.

### Qualcomm draw diagnostics

On a Qualcomm GPU (vendor `0x5143`), or with `DCP_ISSUE84_DIAG=1`, the log starts with `Issue84 diag: active ...`
(including tessellation and geometry support). It then has up to 32 unique `Issue84 diag [<category>]` draws (feedback
loops, snapshots, interpolation gaps, provoking vertex, flat blending, rect and quad lists) and up to five
`Issue84 summary` lines, at frames 300, 1200, 4800, 19200 and 76800 (or after 100000 draws if frames are not counted).
A summary has the draws seen (direct, indirect, indexed, classified, unclassified), primitive types, tessellation draws
and pipelines, unique pipelines, blending, snapshots, feedback hazards, interpolation use, pipelines whose depth or
colour format fell back, the route (interpolation, static pipeline state, vertex input, feedback loop) and the quad list
route: the one requested and the one in effect, the direct quad draws of each route and the indirect ones the indexed
triangles route left on tessellation, then `fixed_vertex_input_draws` and `fixed_vertex_input_pipes`, the draws and
pipelines that hold their own vertex formats.
The startup `Host: process x86-64, native ARM64 (x86-64 emulation)` line tells a Windows on Arm (or translated Linux) machine
from an x86-64 one; its `CPU:` line then names the translator's virtual processor.

## Presentation

Every frame, on the GPU command thread: the game's display buffer, at the render resolution, goes through **SMAA 1x**
(`host_passes/smaa_pass.cpp`, optional), then **FSR 1** when the window is larger than the picture and **RCAS** sharpening
(`host_passes/fsr_pass.cpp`), then the post-process pass into the presentation frame: the largest size with the picture's
aspect ratio that fits the window. The present thread blits that frame into the swapchain image and draws the overlay
(the cheat menu, the game's dialogs, the frame counter) over it. Presentation Letterbox (the default) fits it with its aspect ratio, bars included
(`FitImage`, `MakeImageBlitFit`); Presentation Stretch fills the whole swapchain (`MakeImageBlitStretch`). The value comes
from `dcp.ini` at game start and the presenter checks it every frame. FSR 1 does nothing when the window is the picture's size or smaller; RCAS alone runs only when the
window and the picture have the same size. All of them follow the settings live.

`Presenter::Present` blacks out the swapchain picture's ultrawide side areas, outside its centred 16:9, right after
blitting the finished frame into it and before the layout transition to present: the latest colour write before the
picture reaches the screen, so nothing later (the overlay draws over, never under, and the present itself copies
nothing new) can put a stale picture back into them. It runs whenever `src/ultrawide_hooks.c` says the real loading
or saving fade, or the fixed-screen transition fallback below, is active for the frame being built
(`dcpgpu_ultrawide_side_mask`, a frame-scoped flag read in `PresentUltrawideSideMask`); the areas are
`gpu/shim/dcp_ultrawide_sides.h`'s `SidesOf`, empty at 16:9 or narrower. The centre, and the crest or scene behind
it, are untouched.

On a target taller than 16:9 with True Aspect Ratio, `Presenter::PrepareFrame` blacks out the rows the game's world does not
fill (`HiddenRows`) in the finished frame, after the post-process pass and before any path to the screen. The rows come from
the game's hooks once per frame (`dcpgpu_present_rows`). The OpenGL presenter, which also serves Direct3D 11, does the same.

Swapchain recreation (a window resize, F11, a display mode or VSync change) waits for the device under the queue submission
lock, because the GPU command thread keeps submitting meanwhile. The overlay's redraw of the last frame takes that frame
out of the free queue while it shows it, so the GPU thread can neither draw into it nor recreate it at a new window size.

**Presentation frame pool corruption at the first guest draw (DCP-F83A26).** Logs 523, 594 and 698 (and 321 earlier) each ended with
`CheckFreeQueueFrame`: the three presentation frames cycled correctly on the present thread, then the first
`GetRenderFrame` from the GPU command thread popped `0` or `0x2` from the free queue. Every access to the queue is under
`free_mutex` and every frame pushed in the recorded history was valid, so the queue was overwritten from outside. In all three
the crash follows the first shader compile of the game (`Float32 denorm flushing is not supported`). The race that is
verified in code: `Platform::IrqController` (`core/platform.h`) looked up and inserted its per-interrupt contexts in an
`unordered_map` without a lock, from the guest threads (`RegisterOnce` in `sceVideoOutSubmitEopFlip`, `Register` and
`Unregister` for event queues) and the GPU threads (`Signal` for GfxEop, GfxFlip, GpuIdle and every compute pipe), which meet
for the first time when the first frame is drawn; its `Singleton` instance was also created on first use without
synchronization. Concurrent first-time insertions corrupt the table and the heap behind it. A headless test with
ThreadSanitizer reproduces the table's corruption (31 reported races, then a segmentation fault inside the hash table) and
passes with the fix. That this race wrote the values found in the free queue is **not proven**; it is the only unsynchronized
mutation of shared state on the first-draw path that was found, and the three logs match its timing. The controller now owns
a fixed array of contexts built at construction (no thread ever inserts), its instance is a function-local static, and
`Presenter::vo_buffers_addr`, appended by the guest while the GPU thread searches it, has its own mutex.
`tests/irq_controller_tests.cpp` (`dcp-irq-controller-tests`) covers it. The free queue itself, its lock and its
diagnostic are unchanged: if the same `Presenter diagnostic` line appears again, the cause is elsewhere.

## OpenGL renderer (experimental)

Where this backend came from, and what it does not use, is in [opengl-renderer.md](opengl-renderer.md).

Vulkan is the renderer of the game: the default, and the reference for every behaviour on this page. The launcher's
**Renderer** setting (`renderer` in `dcp.ini`: `auto`, `vulkan13`, `vulkan12`, `vulkan11`, `opengl` or, on Windows, `d3d11`, see docs/LAUNCHER.md) selects it at start; the
Options menu (F1) saves the same setting and it applies the next time the game starts, since a running game cannot change its
renderer.
`dcpgpu_init` (`gpu/shim/dcpgpu.cpp`) resolves the setting through `gpu/shim/dcp_renderer.h`, and the factory in
`video_core/renderer_factory.cpp` creates the presenter behind `video_core/renderer_backend.h`, the only boundary the GPU
front end (Liverpool, VideoOut, guest memory) sees. A window is created for one renderer, so Auto decides before there is a
window: it asks `dcp_check_vulkan` what Vulkan can do and uses OpenGL when that fails. The launcher's own window never uses
Vulkan, OpenGL or the game's renderer: see [Launcher without Vulkan](LAUNCHER.md#launcher-without-vulkan) for its renderer
order and the `--launcher-renderer` recovery option. A Vulkan device that passes the
check and still fails to start is not caught. Vulkan and OpenGL chosen by name never fall back.

`video_core/renderer_opengl` targets OpenGL 3.3 core, which every shader in the game's cache fits:

| Part | How |
|---|---|
| Thread | One context, current on the GPU command thread. EGL allows a surface on one thread only, so the present thread posts its work there (`Presenter::Present`) and a vsync wait holds up that thread |
| Shaders | The same recompiler, then `shader_recompiler/backend/glsl`: GLSL 3.30 from the IR. It refuses what 3.30 cannot express, with the reason in the log, and the draw is skipped |
| Guest buffers | No storage buffers in 3.3: one streaming ring, read by the shaders as a `usamplerBuffer` of dwords and by vertex and index fetch directly. With `ARB_buffer_storage` it stays mapped and fences guard its 16 segments; otherwise each draw maps what it wrote and a wrap orphans the storage |
| Images | `ImageInfo` from the T#, CB and DB as in Vulkan; `vk::Format` is the shared name, mapped in `gl_format.cpp`. Unmapped formats are logged and draw black |
| Detiling | On the CPU (`gl_detile.cpp`, a port of `tiling.comp`): 3.3 has no compute |
| Coherency | `GuestWriteWatch` write protects an image's pages, as Vulkan's `PageManager` does but without its rasterizer: only a page written since the last check gets the image hashed, and only a changed hash uploads it. A written page stays unprotected for 16 frames, doubling up to 1024 for a page that keeps being written, and an image over such a page is hashed the first time each frame uses it, as is one with unmapped pages. Fills and copies the GPU thread makes itself tell the watch first, so they do not fault. A target hashes three windows, so a guest write over it brings guest memory back. Fills and copies from the command stream reach the image at once |
| State | Bindings and fixed-function state go through `GlState`, which drops calls that change nothing. Anything that sets OpenGL state behind it must be followed by `GlState::Invalidate`, as the ImGui overlay is |
| Rect and quad lists | A generated geometry shader completes them, with the fourth vertex of `emit_spirv_quad_rect.cpp` |
| Coordinates | Render targets keep Vulkan's window coordinates: row 0 of an image is OpenGL's y = 0, so only the final picture is flipped. A negative viewport height becomes a flip in the vertex stage, and clip Z [0, w] is converted to [-w, w] |

The game's compute work does not run. A dispatch that clears metadata becomes a clear, shader `0x8d304694` (a dword fill)
writes guest memory directly, and anything else is logged once and skipped.

Not implemented: render target array slices and texture views of later slices, sRGB reinterpretation of an image (logged),
one image bound twice in a draw with different swizzles or mip ranges (they are texture state in 3.3), MSAA (targets
render single sampled), storage images and buffer writes from shaders, depth bounds, indirect
draws and dispatches, depth-stencil copy passes, geometry and tessellation stages, mip level queries, texture gather, sample
shading, scaled MIN/MAX blending that needs a second pass, reads of render targets through guest memory, and per-target
blending below OpenGL 4.0. SMAA, FSR 1, RCAS, the AMD water workaround and the reduced scene targets are Vulkan only; the
OpenGL picture is scaled with a linear filter. Render resolution, True Ultrawide and the frame rate settings act on the
game itself and apply to both renderers. The overlay uses the ImGui OpenGL 3 backend.

Each `OpenGL:` log line names what was refused, once: `OpenGL: first guest draw submitted` and `OpenGL: first guest frame
presented` mark the first real work, and `Renderer: selected <setting>, active <backend>` opens the session.

## Direct3D 11 renderer (experimental)

On Windows, `d3d11` runs this same OpenGL backend as OpenGL ES 3.0 on ANGLE's Direct3D 11 backend, instead of being a
separate renderer. Vulkan and desktop OpenGL do not go through ANGLE. What differs, and what it does not do yet, is in
[d3d11-renderer.md](d3d11-renderer.md).

## Render resolution

`launcher/resolution.c` rewrites the build's 23 display-target sizes (`mov reg, imm32` of 1920 / 3840 and 1080 / 2160;
the tables are in `launcher/game_profile.cpp`) after checking each still holds its original instruction; the game does not
start if one does not. Native in 16:9 leaves the code untouched; the Aspect Ratio setting changes the width of the target
(docs/LAUNCHER.md). `sceKernelIsNeoMode` answers PS4 Pro to the game for a target larger than 1920 × 1080 (1440p, 1800p,
4K and the wider shapes), which selects its larger graphics
memory path; the video core's own GnmDriver packets stay base PS4, which the emulated command processor accepts either
way. In that mode the game tiles textures with the PS4 Pro (alt tile) layout, which the detiler follows from the texture
descriptor: 16 pipes and the alternate bank parameters.

## True Ultrawide

The game builds an orthographic projection for each of its 43 scene passes once, in its pass setup loop, from fixed 16:9
canvases that ignore the render target: 812 × 456 for the world passes and 1280 × 720 for screen-space ones such as the
art panels, fades and manual pages. A wider target therefore stretches them. With True Ultrawide on and a 21:9 or 32:9 target,
the loader points the six `vmovss xmm0, [rip+disp32]` loads of those canvases' left and right extents (image offsets
0x10686, 0x10699, 0x106bb, 0x106d5, 0x106f7 and 0x10703, the same in every verified build) at a read-only page after the
image that holds the extents times the target's shape over 16:9. The top and bottom extents, the game's constants, the
viewports and the presenter are unchanged, so the picture is Hor+: the same vertical view, more of the world at the sides.
Both canvases widen together, which keeps world-anchored UI (health bubbles, signs) over its objects. Before writing, the
loader checks each load's opcode and that its constant holds -640, 640, -406 or 406; if one does not, nothing is written.

Guest hooks (`src/ultrawide_hooks.c`, one record per verified build) install in three groups; a group whose sites do not
match stays off on its own and the log line says which:

- Fill: the colour, textured and gradient quad builders all hand their quad to one 2D submit. At those three calls, a quad
  with no texture and no model matrix, drawn in a 1280 × 720 pass and spanning that whole canvas (fades, menu dims,
  cinematic bars), gets its x scaled by the same factor. Textured quads and everything narrower keep their place.
- World windows: each frame the game copies every pass's matrices and viewport into that frame's set, which the
  executor draws from. Just after each copy, the hook may narrow a world pass's set: its viewport (left, top, right,
  bottom, as the executor programs it) and the inverse clip-space scale and offset on its projection and
  view-projection, so every world point keeps its pixel and only clipping changes. Stage layer i draws in pass i + 1
  with its own parallax (the camera's stage, +0xb8 map, layer pointers at +0x368, x parallax at layer +0x348). Layers
  that move with the playfield layer (stage layer 15, pass 0x10, where characters walk) or faster are clipped to the
  stage's limits (camera +0xe4/+0xe8, seen from where the game put the camera) and to where the playfield layer draws,
  never narrower than the centred 16:9; distant layers keep the whole width and are drawn first, so they show wherever
  a nearer layer stops. A one-screen stage without a playfield layer is an illustration (the guilds, the shop, the
  inn): every world pass keeps the centred 16:9, and each part that covers the whole 16:9 view (the room) is queued
  in the set of the world pass just before its own instead, in a priority bucket after everything already there. That
  set gets the room's pass matrices scaled evenly by the widening and its rows kept to the room's own height, so the
  room fills the frame behind the rest of its pass and still covers what it covered (the inn draws its tavern room in
  pass 0x03 over a hidden picture in pass 0x01). Only the first such part of a pass and the other full-view parts of
  its model are backdrop, and the rows of that first part bound the zoomed picture. A part whose polygons are all bands
  across the 16:9 at the top or bottom of the frame is the screen's black matte (drawn after the NPC). The matte with
  the parts of its pass queued after it (title plate, choice windows), and a full-view part of another model (the guild
  and shop title frame with its long lines, drawn last), go to the set of the next, unused world pass instead, which
  gets their pass's view unzoomed at the whole width: they still draw over the rest of their pass, and the matte's bars
  and the frame's lines reach the frame edges. The game's own pass data and camera are never changed. While the route
  map widget (`DcUi_WorldMap`) draws, the world and pass 0x26 are clipped to the centred 16:9 instead. Entering a
  guild or shop, the game's camera reaches the illustration's narrow stage a frame before any part of its room backs
  it, and leaving one, the room stops before the camera does: on such a frame (illustration, no backdrop found) every
  world pass still only gets the centred 16:9 above, with no part moved into another pass's set, and the final
  presenter blacks out the sides (above) instead of showing whatever was there before. Once a backdrop is found again
  the frame above resumes normally, and once the camera leaves the illustration's stage gameplay resumes; nothing
  is timed or guessed, only `committed.illustration` and whether a backdrop was found that same frame.
- Parts: at the model part draw's call of the render queue, a part's world matrix is adjusted before it is queued. Parts
  of the narration band (message widget type 0x26), and of the dialogue band (type 0x25) when anchored at the screen's
  edge, whose polygons reach past both 16:9 edges are stretched horizontally about their own origin by the widening
  times the share the stage allows, so they reach the frame edges with their ends off screen as at 16:9 while the text,
  drawn separately, is unchanged. Other message bands keep their 16:9 geometry. The town map's two models are scaled
  evenly about the canvas centre, map, markers and player face together, by the widening, capped so its highest marker
  stays on screen; at 32:9 the world beside it is clipped to the map's width.
- Horizontal bands: the town facility frame (the inn's top and bottom bars, lines, title plate and menus, one part in
  pass 0x26), the title frame and black matte bars of a fixed screen, the loading and saving fade's black backing and
  decorative line and, while a fixed screen's backdrop fills the frame, its bottom dialogue band are changed per polygon
  in the model data. A piece that reaches a 16:9 edge continues to the same place in the wider frame: bands and lines
  move only their outer corners, pieces taller than wide (end caps) move whole; everything clear of the edges (title
  plates, ornaments, menus, the fade's crest, text) and every y is left as it is. Each written polygon is remembered, so
  it is never extended twice whatever the animation's matrix, and a reloaded model is extended again.

## True Aspect Ratio

A target of 16:10, 4:3 or 5:4 squeezes the picture because the same two canvases, 812 × 456 and 1280 × 720, always cover
the whole target. With `true_aspect_ratio` on, the canvases keep their width and shape and the target shows what lies above
and below them (Vert+). Growth is the target's height per width over 16:9's, computed from the real render target: × 1.1111
at 16:10, × 1.3333 at 4:3, × 1.4222 at 5:4.

It uses True Ultrawide's hooks (`src/ultrawide_hooks.c`) without its widened projection, and only for these shapes: with 16:9,
21:9 and 32:9 nothing of it runs. Everything happens in the frame commit's copy of each pass, so the game's own passes, camera,
view rectangle, spawns and limits stay those of 16:9.

- **Passes**: each copy's projection, view-projection and window matrices get their y scaled by 1 / growth about the centre.
  Circles stay circles, and the HUD keeps its 16:9 size and places. Pass 0x29, which is the target's own pixels, is left alone.
- **Gameplay** (the playfield layer drew, or the stage is wider than one view): the taller view is centred on the region when it
  is taller than the region, and otherwise moves only as far as the floor or ceiling needs. The 16:9 view always stays inside
  it, so nobody the game shows is cut. The move is eased where the region's height steps and immediate on a camera cut. Each
  layer moves with its own parallax. Rows past the region's art are clipped in the world passes and black on screen.
- **Fixed pictures** (one-screen stages without a playfield, the route map, the town map, the title, menus, the opening, the
  endings and the credits): the world and the screen passes are clipped to the centred 16:9 rows. The game has no prerendered
  video files; these scenes are drawn as models, so they keep their proportions like the rest.
- **Full-width pieces**: fades, menu dims, cinematic bars and flat backings that cross the whole 16:9 and touch its top or
  bottom edge continue to the frame's edge. Everything else keeps its place.
- **Points on the world**: the game places health bars, names, prompts and arrows by converting a point from one pass to
  another with its own passes. `src/pass_points.c` hooks that function, found by signature from the pointer's draw on every
  build, and converts between the world and the screen through what is drawn. It serves Advanced Camera and its zooms in every
  shape too (issue #105).
- **Input**: the mouse, the trackpad, PS Vita Direct Touch and the hand pointer go through the same conversion in reverse, also
  in the rows above and below the 16:9. A finger that lands on black rows is ignored; a drag that starts on the picture can end
  there.

If the hooks do not all verify in an executable, the game renders 16:9 instead and Presentation letterboxes it; the log says
so. The render height is the Render resolution's, so fewer pixels are drawn than at 16:9 of the same height, but more of the
stage is inside them.

**Limitations.** How much of the taller view has art depends on the stage. In an offline measurement of 123
stages, art covered every shown row in 98.5% of the positions checked at 16:9 and 16:10 and in 97% at 4:3 and 5:4, and the stage's
own height filled on average 99.5% of the frame at 16:10, 95% at 4:3 and 90% at 5:4; the rest is black. Objects the game itself removes or wakes up near its own
view can appear or vanish inside the extra rows, because their timing is not changed. World indicators use the previous tick's
view, so they can trail by one frame during a fast camera move. The other players' hand pointers online are placed for
their own 16:9 view. The fixed pictures above are not extended: they have no art past 16:9.

## Advanced Camera

`camera_mode` (Original, Stable, Follow Player) and `camera_zoom` (Dynamic, 50%, 75%, 85%, 100%, 125%) in `dcp.ini`;
both default to Original and Dynamic, where nothing changes. The Options menu (F1, Display page) switches both while
playing. Code: `src/advanced_camera.c`, sharing the camera view and frame commit hooks of True
Ultrawide and True Aspect Ratio (`src/ultrawide_hooks.c`).

**The game's camera.** Each simulation tick the camera task (CUSA10454 1.00 `0x11890`) builds its view rectangle
(`0x10ac0`) and then the view of every stage layer's pass (`0x110b0`). The rectangle starts at 812 × 456 world units
divided by the zoom at `+0xc4`, grows to contain the region rectangle at `+0x88` (the floor-to-ceiling height of the
corridor at the camera's x, in 16:9), is shifted inside it and inside the region's limits (`+0xe4/+0xe8`, eased), and
its centre is written back truncated to whole units. The centre and the zoom come from the camera controller (vtable
`0xaffd40`), a host-replicated object: its gameplay state measures the party's horizontal spread and asks for a zoom of
649.6 / max(300, spread), capped at the area's zoom cap `+0xc8`; the host posts its target and zoom as messages every time
they change, and every peer's follow step moves the centre towards them. The instability players see comes from these
systems together: every move of a party member changes the spread and so the zoom, the corridor height changes the
rectangle while walking, the centre steps by whole units, and online the client follows the host's messages. The view
rectangle and the game's own pass bank are also read by gameplay (map queries with a 50-unit margin, the on-screen test
`0x149c0` of many AI routines, the shared-camera clamp that keeps players inside the view), so none of them is changed.

**What Advanced Camera changes.** Only the frame commit's copy of each main-view world pass, the copy the render
workers draw: its view, view-projection, world-to-window and window-to-world matrices move by the presented centre's
offset times the layer's parallax (`+0x348`; stage layer i draws in pass i + 1, passes `0x2a` and `0x23` at 1) and scale
about the screen centre. Screen passes (HUD, menus, dialogue, fades, the port's overlays) are untouched, so their size and
place stay. The fairy pointer's draw position (a hook at the read of its converted position, found by signature on every
build) moves with the same mapping, so the hand stays over what it points at; picking stays the game's.

- **Original**: the game's centre. **Stable**: the game's centre and zoom through a per-tick filter with a small dead zone
  (2.5% of the width, 4% of the height, 3% of the zoom with Dynamic), easing and a bounded lag; centres are not truncated.
  **Follow Player**: the centre of the one character this PC controls (Character Highlight's seat ownership: owner local
  and, past slot 0, not the AI) at the native follow point (x, y + z), with a vertical dead zone, eased like Stable. No
  live local character (dead, spectating, loading) or several local players on one screen: the game's shared centre.
- **Zoom**: Dynamic keeps the game's zoom. A percentage fixes the view height at 456 / zoom cap (the area's single-player
  framing, which the game itself shows a lone player) divided by the percentage, so 100% is the game's own framing with
  the automatic zoom-out removed and 50% shows twice the width and height.
- **Constraints**, every tick after the target: never wider than the stage (`+0xec/+0xf0`, the whole stage's extent, so
  a combat lock does not hold it; the region's limits when the stage has none) and never past its ends; vertically the
  game's own rule for its rectangle: centred on the region when taller, kept inside otherwise. With a closer view than
  the game's the local players stay inside it when they fit.
- **Suspended**, the game's own view drawn: Original + Dynamic; no main view (title, menus, loading); a stage of one view
  (town facility pictures, the Inn, illustrated scenes); and, eased quickly, while the camera controller's override mask
  (`+0xaf8` bits 0-2: a script's or a boss's target or zoom) is set. A jump of the game's camera (more than half a view,
  a zoom change of more than 35%, another stage) starts the presented camera again at its target.

**True Ultrawide.** Both run in the same two hooks, in a fixed order: at the view build the camera is read; at the first
pass of each commit Advanced Camera settles its transform and True Ultrawide its windows around the presented centre and
width; for each pass the world move comes first and True Ultrawide's clip-space window second. Zoom acts on the world
scale and True Ultrawide on the canvas width, so neither is applied twice. True Ultrawide's one-screen pictures are
fixed screens for both.

**True Aspect Ratio.** Advanced Camera settles its centre and zoom for the 16:9 view first; the taller view is then built
around that result and kept inside the region, so every mode and zoom combines with 16:10, 4:3 and 5:4.

**Native frames.** The camera is decided once per simulation tick; the render thread's extra frames interpolate the
moved parts in screen space as before, and its camera-cut test sees the presented matrices, so a jump is not smeared.

**Limitations.** Objects the game culls because they are outside its own view (map records past the 50-unit margin)
can appear late at the edges of a wider or offset view. A view wider than the region's art (the corridor's art above or
below, far background layers) can show their ends at 50% in some stages. World-space indicators, absolute touch (PS Vita Direct
Touch) and the cursor follow the presented camera (`src/pass_points.c`), the indicators one tick behind it.
Fixed zoom changes the reach of the camera but not the movement limits: players are still held inside the game's own
view. Local co-op keeps one shared screen.

## Texture filtering

Texture filtering 2x to 16x replaces the filter of the game's mipmapped bilinear samplers in graphics draws with anisotropic
filtering, unless the game already asks for at least as much; depth samplers and compute shaders keep theirs. Samplers are
cached by their final state and the device's `maxSamplerAnisotropy` and `samplerAnisotropy` feature limit what reaches
Vulkan.

## Removed

The video core came with God of War III's temporal upscaler (FSR 3.1, FSR 4, DLSS and TAA), its camera and object motion
vectors and their settings. Dragon's Crown Pro never ran them; they were removed, together with every inherited environment
switch. HDR and MSAA are not offered (docs/LAUNCHER.md).

## Developer diagnostics

Off unless set to `1` (or a value), never written to `dcp.ini`, and none changes what is drawn:

| Variable | Effect |
|---|---|
| `DCP_VK_VALIDATION`, `DCP_VK_VALIDATION_SYNC` | Vulkan validation layers (core, synchronization) |
| `DCP_VK_MARKERS` | Vulkan debug labels for graphics debuggers |
| `DCP_DUMP_SHADERS` | Shader dumps under `user\shader\dumps` |
| `DCP_GPU_LOG` | Video core log level: `trace`, `debug`, `info`, `warning` (default), `error` |
| `DCP_GPU_PROFILE` | GPU time per render pass and dispatch every 5 seconds |
| `DCP_INPUT_LATENCY_TRACE=1` | Input and presentation delays, one log line each every 5 seconds |
| `DCP_PERF_DIAG`, `DCP_RECORDER_TRACE`, `DCP_DCB_STATS`, `DCP_WARN_META_TEXTURE` | Wait, recorder, command buffer and metadata diagnostics |
| `DCP_CAPTURE_TRIGGER=<file>`, `DCP_CAPTURE_DIR` | Creating the file records the passes of the next frame (default folder `user\captures`) |
| `DCP_WRITE_LOG=1` or `2` | The GPU's last writes to guest memory, printed with a fault report |

## Runtime switches

The PS4 runtime's own environment variables, for testing and diagnosis:

| Variable | Effect |
|---|---|
| `DCP_LANGUAGE` | System language number reported to the game (default 1, English); overrides the launcher's Menu & Subtitles |
| `DCP_USER_NAME` | Player name reported to the game (default `Player`) |
| `DCP_KEY_MAP`, `DCP_PAD_MAP` | Keyboard or controller button remap, e.g. `cross=Q,square=Left Shift` (`runtime_pad.c`) |
| `DCP_PAD_FILE`, `DCP_PAD_RECORD`, `DCP_PAD_REPLAY` | Scripted input, F9 recording and replay for automated runs |
| `DCP_IME_TEXT` | Answers the game's text dialog with this text |
| `DCP_AUDIO=none` | No audio device (a silent timer sink); `DCP_AUDIO_DUMP`, `DCP_AUDIO_STATS` dump or count audio |
| `DCP_FILE_TRACE`, `DCP_TRACE_SEMA` | Every file the game opens; blocking semaphore waits |
| `DCP_STRICT_HANDLES` | Invalid Windows handle use raises an exception (fault report) |
| `DCP_EMULATE_LZCNT` | Rewrites the game's LZCNT instructions even on a processor that has LZCNT, to test the path used without it |
| `DCP_DMEM_MB` | Direct memory reported to the game, raised above the retail 5056 MiB (up to 16384) |
| `DCP_VERTEX_INPUT` | `static` or `dynamic` forces where Vulkan vertex formats and strides come from (automatic otherwise) |
| `DCP_LAUNCHER_SHOTS` | Used by `tests/launcher_shots.cpp`: renders the launcher pages into PNGs and quits |
