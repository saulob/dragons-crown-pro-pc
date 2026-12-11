// Renderer selection tests: the Renderer setting, Auto's fallback and the OpenGL requirements. Pure logic plus the
// sources that must agree with it: no window, no OpenGL or Vulkan context, no game files.
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

#include "dcp_renderer.h"
#include "video_core/renderer_opengl/gl_capabilities.h"
#include "video_core/renderer_opengl/gl_primitives.h"

namespace {

int g_checks = 0;
int g_failures = 0;

#define CHECK(condition)                                                                                       \
    do {                                                                                                       \
        ++g_checks;                                                                                            \
        if (!(condition)) {                                                                                    \
            ++g_failures;                                                                                      \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition);                                  \
        }                                                                                                      \
    } while (0)

std::string ReadAll(const std::string& relative) {
    std::ifstream file(std::string(DCP_SOURCE_DIR) + "/" + relative, std::ios::binary);
    std::ostringstream text;
    text << file.rdbuf();
    return text.str();
}

void TestParse() {
    using namespace DcpRenderer;
    CHECK(ChoiceKeys[Auto] == "auto" && ChoiceKeys[Vulkan13] == "vulkan13" && ChoiceKeys[Vulkan12] == "vulkan12" &&
          ChoiceKeys[Vulkan11] == "vulkan11" && ChoiceKeys[DcpRenderer::OpenGL] == "opengl");
    for (size_t i = 0; i < ChoiceKeys.size(); ++i) {
        CHECK(ParseChoice(ChoiceKeys[i], true) == Choice(i));
    }
    CHECK(ParseChoice("auto") == Auto);
    CHECK(ParseChoice("opengl") == DcpRenderer::OpenGL);
    // Unknown values are Auto, the default.
    for (const char* invalid : {"", "OpenGL", "direct3d", "Vulkan", "vulkan14", "vulkan10", "vulkan 1.2", "auto "}) {
        CHECK(ParseChoice(invalid) == Auto);
    }
    CHECK(Choice(0) == Auto);
    CHECK(IsVulkan(Auto) && IsVulkan(Vulkan13) && IsVulkan(Vulkan12) && IsVulkan(Vulkan11));
    CHECK(!IsVulkan(DcpRenderer::OpenGL) && !IsVulkan(Direct3D11));
    CHECK(VulkanProfile(Auto) == VulkanCompat::Profile::Auto);
    CHECK(VulkanProfile(Vulkan13) == VulkanCompat::Profile::Vulkan13);
    CHECK(VulkanProfile(Vulkan12) == VulkanCompat::Profile::Vulkan12);
    CHECK(VulkanProfile(Vulkan11) == VulkanCompat::Profile::Vulkan11);
    CHECK(VulkanProfile(DcpRenderer::OpenGL) == VulkanCompat::Profile::Auto);
}

// dcp.ini files written while Renderer and Vulkan Compatibility were two settings keep what they asked for.
void TestMigration() {
    using namespace DcpRenderer;
    // renderer=vulkan was the old default: Vulkan at the best level, which Auto now is.
    CHECK(Migrate("vulkan", "") == Auto);
    CHECK(Migrate("vulkan", "auto") == Auto);
    CHECK(Migrate("auto", "") == Auto);
    CHECK(Migrate("auto", "auto") == Auto);
    CHECK(Migrate("", "") == Auto);
    // An explicit Vulkan level is never lost, whichever of the old Vulkan renderer values it came with.
    for (const char* renderer : {"vulkan", "auto", ""}) {
        CHECK(Migrate(renderer, "vulkan13") == Vulkan13);
        CHECK(Migrate(renderer, "vulkan12") == Vulkan12);
        CHECK(Migrate(renderer, "vulkan11") == Vulkan11);
        CHECK(Migrate(renderer, "vulkan9") == Auto);
        CHECK(Migrate(renderer, "Vulkan12") == Auto);
    }
    // OpenGL and Direct3D 11 stay as they were, whatever the retired key said.
    for (const char* legacy : {"", "auto", "vulkan13", "vulkan12", "vulkan11"}) {
        CHECK(Migrate("opengl", legacy) == DcpRenderer::OpenGL);
        CHECK(Migrate("d3d11", legacy, true) == Direct3D11);
        CHECK(Migrate("direct3d11", legacy, true) == Direct3D11);
        // Direct3D 11 does not exist on Linux: Auto, never a Vulkan level the user did not pick for this renderer.
        CHECK(Migrate("d3d11", legacy, false) == Auto);
        CHECK(Migrate("direct3d11", legacy, false) == Auto);
    }
    // A file already in the new form wins over a stale retired key.
    CHECK(Migrate("vulkan13", "vulkan11") == Vulkan13);
    CHECK(Migrate("vulkan11", "vulkan13") == Vulkan11);
    CHECK(std::string(LegacyVulkanCompatibilityKey) == "vulkan_compatibility");
}

void TestResolve() {
    using namespace DcpRenderer;
    for (const Choice vulkan : {Vulkan13, Vulkan12, Vulkan11}) {
        CHECK(Resolve(vulkan, true, "").backend == Backend::Vulkan);
    }
    CHECK(Resolve(DcpRenderer::OpenGL, true, "").backend == Backend::OpenGL);
    CHECK(Resolve(DcpRenderer::OpenGL, true, "").fallback_reason.empty());
    CHECK(Resolve(Auto, true, "").backend == Backend::Vulkan);
    CHECK(Resolve(Auto, true, "").fallback_reason.empty());

    const auto fallback = Resolve(Auto, false, "No Vulkan graphics driver was found.");
    CHECK(fallback.backend == Backend::OpenGL);
    CHECK(fallback.fallback_reason == "No Vulkan graphics driver was found.");

    // A renderer or Vulkan level chosen by name is never replaced, working or not.
    for (const Choice vulkan : {Vulkan13, Vulkan12, Vulkan11}) {
        const auto explicit_vulkan = Resolve(vulkan, false, "No Vulkan graphics driver was found.");
        CHECK(explicit_vulkan.backend == Backend::Vulkan);
        CHECK(explicit_vulkan.fallback_reason.empty());
    }
    CHECK(Resolve(DcpRenderer::OpenGL, false, "anything").backend == Backend::OpenGL);
    CHECK(Resolve(DcpRenderer::OpenGL, false, "anything").fallback_reason.empty());
}

void TestDirect3D11() {
    using namespace DcpRenderer;
    CHECK(ParseChoice("d3d11", true) == Direct3D11);
    CHECK(ParseChoice("d3d11", false) == Auto);
    CHECK(ParseChoice("D3D11", true) == Auto);
    CHECK(ParseChoice("direct3d11", true) == Direct3D11);
    Choice found{};
    CHECK(!FindChoice("d3d11", found, false) && FindChoice("d3d11", found, true) && found == Direct3D11);
    CHECK(ChoiceKeys[Direct3D11] == "d3d11");
    CHECK(std::string(BackendName(Backend::Direct3D11)) == "Direct3D 11 via ANGLE");

    // Chosen by name it starts or fails as itself, and Auto keeps its one fallback.
    const auto named = Resolve(Direct3D11, false, "No Vulkan graphics driver was found.");
    CHECK(named.backend == Backend::Direct3D11);
    CHECK(named.fallback_reason.empty());
    CHECK(Resolve(Direct3D11, true, "").backend == Backend::Direct3D11);
    CHECK(Resolve(Auto, false, "anything").backend == Backend::OpenGL);
    CHECK(Resolve(Auto, true, "").backend == Backend::Vulkan);
}

void TestDirect3D11Windows() {
    const std::string settings = ReadAll("launcher/settings.h");
    const size_t entry = settings.find("{\"d3d11\", \"Direct3D 11 (Experimental)\"}");
    CHECK(entry != std::string::npos);
    CHECK(settings.rfind("#ifdef _WIN32", entry) != std::string::npos);
    CHECK(settings.find("#endif", entry) != std::string::npos);
    const std::string menu = ReadAll("gpu/shim/dcp_options_menu.h");
    const size_t row = menu.find("{\"d3d11\", \"Direct3D 11 (Experimental)\"}");
    CHECK(row != std::string::npos);
    CHECK(menu.rfind("#ifdef _WIN32", row) > menu.rfind("#endif", row) ||
          menu.rfind("#endif", row) == std::string::npos);

    const std::string angle = ReadAll("gpu/shadps4/video_core/renderer_opengl/gl_angle.cpp");
    CHECK(angle.find("SDL_HINT_OPENGL_ES_DRIVER") != std::string::npos);
    CHECK(angle.find("SDL_HINT_VIDEO_EGL_ALLOW_GETDISPLAY_FALLBACK, \"0\"") != std::string::npos);
    CHECK(angle.find("PlatformAngleTypeD3D11") != std::string::npos);
    CHECK(angle.find("#ifdef _WIN32") != std::string::npos);
    CHECK(angle.find("LoadBesideExecutable(L\"libGLESv2.dll\")") != std::string::npos);
    CHECK(angle.find("LoadBesideExecutable(L\"libEGL.dll\")") != std::string::npos);

    // Native OpenGL keeps its own window path and never asks for ANGLE.
    const std::string window = ReadAll("gpu/shim/window.cpp");
    const size_t native = window.find("if (api == GraphicsApi::OpenGL) {");
    const size_t core = window.find("SDL_GL_CONTEXT_PROFILE_CORE", native);
    CHECK(native != std::string::npos && core != std::string::npos);
    CHECK(window.find("SDL_GL_CONTEXT_PROFILE_ES") == std::string::npos);
    CHECK(window.find("RequestAngleDirect3D11") < native);

    const std::string portuguese = ReadAll("launcher/localization/pt_br_ui_text.cpp");
    CHECK(portuguese.find("Direct3D 11 (Experimental)\tDirect3D 11 (Experimental)") != std::string::npos);
    CHECK(portuguese.find("OpenGL e Direct3D 11 s") != std::string::npos);
    CHECK(ReadAll("gpu/angle-runtime.txt").find("clang64/bin/libGLESv2.dll") != std::string::npos);
}

// Non-indexed rectangles keep the attribute path that was validated at run time.
void TestRectPathsStaySeparate() {
    using OpenGL::RectListUsesTables;
    CHECK(!RectListUsesTables(true, false, true));
    CHECK(!RectListUsesTables(true, false, false));
    CHECK(!RectListUsesTables(true, true, false));
    CHECK(!RectListUsesTables(false, true, true));
    CHECK(RectListUsesTables(true, true, true));

    const std::string rasterizer = ReadAll("gpu/shadps4/video_core/renderer_opengl/gl_rasterizer.cpp");
    CHECK(rasterizer.find("RectListUsesTables(rect_list, is_indexed, indexed_rect_tables)") != std::string::npos);
    CHECK(rasterizer.find("rect_tables ? PrepareIndexedRectangles(") != std::string::npos);
    CHECK(rasterizer.find("BindVertexInputs(*program, instance_offset, moved_vertices, rect_list)") != std::string::npos);
    CHECK(rasterizer.find("if (rect_list && is_indexed && !rect_tables) {") < rasterizer.find("AttachedTargets targets{};\n    if (!BindTargets(*program, targets)) {"));
    CHECK(rasterizer.find("Report(\"indexed rectangle lists are not implemented\");") != std::string::npos);
    size_t calls = 0;
    for (size_t at = rasterizer.find("PrepareIndexedRectangles("); at != std::string::npos;
         at = rasterizer.find("PrepareIndexedRectangles(", at + 1)) {
        ++calls;
    }
    CHECK(calls == 2);
}

void TestLauncherAgrees() {
    const std::string settings = ReadAll("launcher/settings.h");
    for (const auto key : DcpRenderer::ChoiceKeys) {
        CHECK(settings.find("{\"" + std::string(key) + "\", ") != std::string::npos);
    }
    CHECK(settings.find("kRendererKey[] = \"renderer\"") != std::string::npos);
    CHECK(settings.find("kDefaultRenderer[] = \"auto\"") != std::string::npos);
    CHECK(settings.find("\"OpenGL (Experimental)\"") != std::string::npos);
    // The launcher and the Options menu offer the same choices, in the same order and with the same names.
    const std::string menu = ReadAll("gpu/shim/dcp_options_menu.h");
    const char* order[] = {"{\"auto\", \"Auto (Recommended)\"}", "{\"vulkan13\", \"Vulkan 1.3\"}",
                           "{\"vulkan12\", \"Vulkan 1.2 (Experimental)\"}", "{\"vulkan11\", \"Vulkan 1.1 (Experimental)\"}",
                           "{\"opengl\", \"OpenGL (Experimental)\"}", "{\"d3d11\", \"Direct3D 11 (Experimental)\"}"};
    size_t in_settings = 0, in_menu = 0;
    for (const char* entry : order) {
        const size_t at_settings = settings.find(entry), at_menu = menu.find(entry);
        CHECK(at_settings != std::string::npos && at_settings > in_settings);
        CHECK(at_menu != std::string::npos && at_menu > in_menu);
        in_settings = at_settings;
        in_menu = at_menu;
    }
    CHECK(settings.find("kVulkanCompatibilityKey") == std::string::npos);

    const std::string shim = ReadAll("gpu/shim/dcp_settings.cpp");
    CHECK(shim.find("key == \"renderer\"") != std::string::npos);

    const std::string launcher = ReadAll("launcher/launcher.cpp");
    const size_t renderer = launcher.find("RendererRow(ui);");
    const size_t card = launcher.find("ui.Row(\"Graphics card\"");
    CHECK(renderer != std::string::npos && card != std::string::npos && renderer < card);

    const std::string portuguese = ReadAll("launcher/localization/pt_br_ui_text.cpp");
    CHECK(portuguese.find("Renderer\tRenderizador") != std::string::npos);
    CHECK(launcher.find("VulkanCompatibilityRow") == std::string::npos && launcher.find("\"Vulkan Compatibility\"") == std::string::npos);
    CHECK(portuguese.find("\nVulkan Compatibility\t") == std::string::npos);
    for (const char* text : {"Auto (Recommended)", "Vulkan 1.2 (Experimental)", "Vulkan 1.1 (Experimental)",
                             "OpenGL (Experimental)", "(not supported)", "Auto uses %s on this graphics card.",
                             "This graphics card cannot use %s. Missing: %s."}) {
        CHECK(portuguese.find(std::string("\n") + text + "\t") != std::string::npos);
    }
    const std::string help = launcher.substr(launcher.find("constexpr char kRendererHelp[]"), 1600);
    for (const char* part : {"Auto picks the best renderer and Vulkan version", "Vulkan 1.3 is the standard renderer",
                             "experimental modes for older graphics cards and drivers", "can be",
                             "not every Vulkan 1.2 or 1.1 card can run them", "next time the game starts"}) {
        CHECK(help.find(part) != std::string::npos);
    }
}

// The game code stays out of renderer choices: only the factory and the window know both.
void TestBoundary() {
    const std::string liverpool = ReadAll("gpu/shadps4/video_core/amdgpu/liverpool.cpp");
    CHECK(liverpool.find("Vulkan::Rasterizer") == std::string::npos);
    CHECK(liverpool.find("OpenGL") == std::string::npos);
    const std::string driver = ReadAll("gpu/shadps4/core/libraries/videoout/driver.cpp");
    CHECK(driver.find("Vulkan::Presenter") == std::string::npos);
    CHECK(driver.find("OpenGL") == std::string::npos);
    const std::string factory = ReadAll("gpu/shadps4/video_core/renderer_factory.cpp");
    CHECK(factory.find("make_unique<Vulkan::Presenter>") != std::string::npos);
    CHECK(factory.find("make_unique<OpenGL::Presenter>") != std::string::npos);
    CHECK(factory.find("Active() == DcpRenderer::Backend::Vulkan") != std::string::npos);
    // Only a headless boot has no window, and only it gets the Null renderer; nothing else opens a window for it.
    CHECK(factory.find("if (!window) {\n        return CreateNullPresenter(liverpool);\n    }") != std::string::npos);
    const std::string glue = ReadAll("gpu/shim/dcpgpu.cpp");
    CHECK(glue.find("if (config->headless) {") != std::string::npos &&
          glue.find("if (config->headless) {") < glue.find("StartWindow(config->title"));
    CHECK(glue.find("if (!config->headless) SelectRenderer();") != std::string::npos);
    const std::string null_backend = ReadAll("gpu/shadps4/video_core/renderer_null/null_backend.cpp");
    CHECK(null_backend.find("SDL") == std::string::npos && null_backend.find("gl::") == std::string::npos &&
          null_backend.find("vk::") == std::string::npos);
    CHECK(null_backend.find("liverpool->BindRasterizer(this);") != std::string::npos);
}

void TestRequirements() {
    OpenGL::Capabilities caps;
    caps.major = 3;
    caps.minor = 3;
    caps.s3tc = true;
    caps.max_texture_buffer_texels = OpenGL::MinimumRingTexels;
    CHECK(OpenGL::MissingRequirement(caps).empty());

    auto old_context = caps;
    old_context.minor = 2;
    CHECK(OpenGL::MissingRequirement(old_context).find("3.3") != std::string::npos);
    auto no_s3tc = caps;
    no_s3tc.s3tc = false;
    CHECK(OpenGL::MissingRequirement(no_s3tc).find("s3tc") != std::string::npos);
    auto small_buffers = caps;
    small_buffers.max_texture_buffer_texels = 65536;
    CHECK(OpenGL::MissingRequirement(small_buffers).find("texture buffer") != std::string::npos);

    auto newer = caps;
    newer.major = 4;
    newer.minor = 0;
    CHECK(OpenGL::MissingRequirement(newer).empty());
}

void TestGlesRequirements() {
    OpenGL::Capabilities caps;
    caps.gles = true;
    caps.major = 3;
    caps.s3tc = true;
    caps.draw_buffers_blend = true;
    caps.max_texture_size = OpenGL::MinimumGlesTextureSize;
    CHECK(OpenGL::MissingRequirement(caps).empty());

    auto level_10_0 = caps;
    level_10_0.major = 2;
    CHECK(OpenGL::MissingRequirement(level_10_0).find("10_1") != std::string::npos);
    auto no_s3tc = caps;
    no_s3tc.s3tc = false;
    CHECK(OpenGL::MissingRequirement(no_s3tc).find("s3tc") != std::string::npos);
    auto no_blend = caps;
    no_blend.draw_buffers_blend = false;
    CHECK(OpenGL::MissingRequirement(no_blend).find("draw_buffers_indexed") != std::string::npos);
    auto small = caps;
    small.max_texture_size = 2048;
    CHECK(OpenGL::MissingRequirement(small).find("4096") != std::string::npos);

    using OpenGL::IsAngleDirect3D11;
    CHECK(IsAngleDirect3D11("ANGLE (NVIDIA, NVIDIA GeForce RTX 4070 (0x00002786) Direct3D11 vs_5_0 ps_5_0, D3D11-32.0.15)"));
    CHECK(!IsAngleDirect3D11("ANGLE (NVIDIA, NVIDIA GeForce RTX 4070 Direct3D9Ex vs_3_0 ps_3_0)"));
    CHECK(!IsAngleDirect3D11("ANGLE (NVIDIA, Vulkan 1.3.280, NVIDIA GeForce RTX 4070)"));
    CHECK(!IsAngleDirect3D11("NVIDIA GeForce RTX 4070/PCIe/SSE2"));
}

} // namespace

int main() {
    TestParse();
    TestMigration();
    TestResolve();
    TestDirect3D11();
    TestDirect3D11Windows();
    TestRectPathsStaySeparate();
    TestGlesRequirements();
    TestLauncherAgrees();
    TestBoundary();
    TestRequirements();
    std::printf("renderer selection tests: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
