// Glue between the C loader (src/dcpgpu.h) and the vendored shadPS4 video core.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <SDL3/SDL.h>
#include <boost/asio/io_context.hpp>
#include "common/polyfill_thread.h"
#include "dcp_copy_pool.h"
#include "dcp_frame_pacing.h"
#include "dcp_latency_trace.h"
#include "dcp_overlay.h"
#include "dcp_milestone.h"
#include "dcp_renderer.h"
#include "dcp_png.h"
#include "dcp_settings.h"
#include "dcp_toggles.h"
#include "dcp_write_log.h"
#include "dcpgpu.h"
#include "common/elf_info.h"
#include "common/logging/log.h"
#include "common/path_util.h"
#include "common/rdtsc.h"
#include "video_core/renderdoc.h"
#include "video_core/renderer_null/null_backend.h"
#include "core/libraries/kernel/orbis_error.h"
#include "core/libraries/libs.h"
#include "core/memory.h"
#include "core/signals.h"
#include "sdl_window.h"
#include "video_core/renderer_vulkan/vk_pixel_diag.h"
#include "video_core/renderer_vulkan/vk_rasterizer.h"

extern "C" {
// runtime_memory.c
int runtime_memory_is_mapped(uintptr_t address, uint64_t size);
int runtime_memory_write_backing(uintptr_t address, const void* data, uint64_t size);
uint64_t runtime_memory_clamp(uintptr_t address, uint64_t size);
int runtime_memory_region(uintptr_t address, uintptr_t* start, uintptr_t* end, int* mapped);
void runtime_memory_gpu_protect(uintptr_t address, uint64_t size, int read, int write);
typedef void (*RuntimeGpuRange)(uintptr_t address, uint64_t size);
// runtime_kernel.c: one clock for guest and GPU timestamps
uint64_t runtime_process_time_us(void);
uint64_t runtime_process_time_counter(void);
uint64_t runtime_tsc_frequency(void);
int32_t* runtime_errno(void);
void runtime_memory_set_gpu_hooks(RuntimeGpuRange map, RuntimeGpuRange unmap, RuntimeGpuRange invalidate);
// dcp_gpu_list.cpp
int dcp_check_vulkan(char* cause, size_t cause_size, char* advice, size_t advice_size);
int dcp_vulkan_profile_blocks(void);
// runtime.c
void runtime_exit_step(void);
// runtime_log.c
void runtime_log_flush(void);
void runtime_log_mark_clean_exit(void);
void runtime_log_finalize(void);
// startup_phase.c
void dcp_startup_phase(const char* phase);
void dcp_startup_exit_report(void);
}

Frontend::WindowSDL* g_window = nullptr;

namespace Libraries::GnmDriver { void RegisterLib(Core::Loader::SymbolsResolver* sym); }
namespace Libraries::VideoOut { void RegisterLib(Core::Loader::SymbolsResolver* sym); }
namespace Libraries::Kernel { void RegisterEventQueue(Core::Loader::SymbolsResolver* sym); }

namespace {
struct Symbol {
    std::string nid, library, module;
    u64 address;
};
std::vector<Symbol> g_symbols;
u32 g_sdk_version;
} // namespace

namespace Core::Loader {
void SymbolsResolver::AddSymbol(const char* nid, const char* library, const char* module, SymbolType,
                                u64 address) {
    g_symbols.push_back({nid, library, module, address});
}
} // namespace Core::Loader

// ElfInfo's fields are private to Core::Emulator; the port fills them here.
namespace Core {
class Emulator {
public:
    static void FillElfInfo(const DcpGpuConfig& config) {
        auto& info = Common::ElfInfo::Instance();
        info.initialized = true;
        info.game_serial = config.serial ? config.serial : "UNKNOWN";
        info.title = config.title ? config.title : "";
        info.sdk_ver = config.sdk_version;
        info.psf_attributes.raw = config.psf_attributes;
    }
};

void MemoryManager::SetRasterizer(VideoCore::RasterizerBackend* rasterizer_) {
    rasterizer = rasterizer_;
    // Existing guest mappings are replayed by the runtime when hooks are installed.
    runtime_memory_set_gpu_hooks(
        [](uintptr_t address, uint64_t size) {
            auto* r = Memory::Instance()->GetRasterizer();
            r->RegisterMemory(address, size);
            r->MapMemory(address, size);
        },
        [](uintptr_t address, uint64_t size) { Memory::Instance()->GetRasterizer()->UnmapMemory(address, size); },
        [](uintptr_t address, uint64_t size) {
            Memory::Instance()->GetRasterizer()->InvalidateMemory(address, size);
        });
}
void MemoryManager::InvalidateMemory(VAddr address, u64 size) {
    if (rasterizer) rasterizer->InvalidateMemory(address, size);
}
u64 MemoryManager::ClampRangeSize(VAddr virtual_addr, u64 size) {
    return runtime_memory_clamp(virtual_addr, size);
}
static void CopySparseSerial(VAddr source, u8* dest, u64 size) {
    while (size) {
        uintptr_t start = 0, end = 0;
        int mapped = 0;
        if (!runtime_memory_region(source, &start, &end, &mapped)) {
            end = source + size;
        }
        const u64 n = std::min<u64>(size, end - source);
        if (mapped) std::memcpy(dest, reinterpret_cast<const void*>(source), n);
        else std::memset(dest, 0, n);
        source += n; dest += n; size -= n;
    }
}
void MemoryManager::CopySparseMemory(VAddr source, u8* dest, u64 size) {
    // Large uploads (streaming) are split across the copy threads.
    constexpr u64 Chunk = 512 * 1024;
    if (size < 4 * Chunk || !DcpCopyPool::Enabled()) {
        return CopySparseSerial(source, dest, size);
    }
    DcpCopyPool::ParallelFor((size + Chunk - 1) / Chunk, [&](std::size_t i) {
        const u64 offset = i * Chunk;
        CopySparseSerial(source + offset, dest + offset, std::min(Chunk, size - offset));
    });
}
bool MemoryManager::TryWriteBacking(void* address, const void* data, u64 size) {
    DcpWriteLog::Note(reinterpret_cast<uintptr_t>(address), data, size, DcpWriteLog::Backing);
    return runtime_memory_write_backing(reinterpret_cast<uintptr_t>(address), data, size) != 0;
}
void AddressSpace::Protect(VAddr virtual_addr, u64 size, MemoryPermission perms) {
    DcpStats::Timer timer{DcpStats::t_protect};
    const u64 pages = (size + 4095) / 4096;
    DcpStats::protect_calls.fetch_add(1, std::memory_order_relaxed);
    DcpStats::protect_pages.fetch_add(pages, std::memory_order_relaxed);
    if (!True(perms & MemoryPermission::Write)) {
        DcpStats::protect_revoke_calls.fetch_add(1, std::memory_order_relaxed);
        DcpStats::protect_revoke_pages.fetch_add(pages, std::memory_order_relaxed);
    }
    runtime_memory_gpu_protect(virtual_addr, size, True(perms & MemoryPermission::Read),
                               True(perms & MemoryPermission::Write));
}
boost::icl::interval_set<VAddr> AddressSpace::GetUsableRegions() {
    boost::icl::interval_set<VAddr> set;
    set += boost::icl::interval<VAddr>::right_open(0x10'0000'0000ULL, 0xfc'0000'0000ULL);
    return set;
}
} // namespace Core

// Kernel services the vendored libraries call directly.
namespace Libraries::Kernel {
u64 PS4_SYSV_ABI sceKernelGetTscFrequency() { return runtime_tsc_frequency(); }
u64 PS4_SYSV_ABI sceKernelReadTsc() { return Common::FencedRDTSC(); }
u64 PS4_SYSV_ABI sceKernelGetProcessTime() { return runtime_process_time_us(); }
u64 PS4_SYSV_ABI sceKernelGetProcessTimeCounter() { return runtime_process_time_counter(); }
u64 PS4_SYSV_ABI sceKernelGetProcessTimeCounterFrequency() { return 1'000'000'000; }
// The video core's own GnmDriver packets stay base PS4; the game's answer comes from runtime_dcp.c.
s32 PS4_SYSV_ABI sceKernelIsNeoMode() { return 0; }
s32 PS4_SYSV_ABI sceKernelGetCompiledSdkVersion(s32* ver) {
    if (!ver) return ORBIS_KERNEL_ERROR_EINVAL;
    *ver = s32(g_sdk_version);
    return ORBIS_OK;
}
s32 PS4_SYSV_ABI sceKernelUsleep(u32 microseconds) {
    std::this_thread::sleep_for(std::chrono::microseconds(microseconds));
    return ORBIS_OK;
}
} // namespace Libraries::Kernel

namespace {
// SDL video must be driven from one thread: the window lives on its own host thread.
std::thread g_window_thread;
std::mutex g_window_mutex;
std::condition_variable g_window_cv;
bool g_window_ready;
std::mutex g_last_error_mutex;
std::string g_last_error;
} // namespace

extern "C" const char* dcpgpu_last_error(void) {
    std::scoped_lock lock{g_last_error_mutex};
    return g_last_error.c_str();
}

// Stable capability identity verified in the packaged native library by tools/build-android.ps1.
// dcpgpu_init prints it, so optimized and gc-sections builds keep the string exactly when the video core is linked.
static const char kVideoCoreCapabilityIdentity[] = "DCP_CAPABILITY:VIDEO_CORE=vulkan-shadps4-v1";

extern "C" const char* dcpgpu_video_core_identity(void) {
    return kVideoCoreCapabilityIdentity;
}

extern "C" int dcpgpu_available(void) {
    return 1;
}

// Each renderer needs its own kind of window, so Auto asks whether Vulkan can run before there is one.
static void SelectRenderer() {
#ifdef __ANDROID__
    // Vulkan is the only renderer built: it starts and reports what the device lacks.
    const auto choice = DcpRenderer::Auto;
    const char* cause = "";
    const bool vulkan_usable = true;
#else
    const auto choice = DcpRenderer::Choice(DcpSettings::Get().renderer.load());
    char cause[320] = "", advice[320] = "";
    // A Vulkan level forced by DCP_VULKAN_PROFILE keeps Vulkan: the renderer then reports what it lacks.
    const bool vulkan_usable = choice != DcpRenderer::Auto ||
                               dcp_check_vulkan(cause, sizeof(cause), advice, sizeof(advice)) ||
                               dcp_vulkan_profile_blocks();
#endif
    const auto resolution = DcpRenderer::Resolve(choice, vulkan_usable, cause);
    DcpRenderer::SetActive(resolution.backend);
    std::printf("Renderer: selected %s, active %s\n",
                std::string(DcpRenderer::ChoiceKeys[choice]).c_str(),
                DcpRenderer::BackendName(resolution.backend));
    if (resolution.backend == DcpRenderer::Backend::Vulkan) {
        std::printf("Renderer: Vulkan level requested %s\n",
                    std::string(VulkanCompat::ProfileName(DcpRenderer::VulkanProfile(choice))).c_str());
    }
    if (!resolution.fallback_reason.empty()) {
        std::printf("Renderer: Auto fell back to OpenGL: %s\n", resolution.fallback_reason.c_str());
    }
}

static_assert(DCP_GPU_FEATURE_RENDER_RESOLUTION == DcpSettings::RenderResolution &&
              DCP_GPU_FEATURE_TRUE_ULTRAWIDE == DcpSettings::TrueUltrawide &&
              DCP_GPU_FEATURE_VOICE_LANGUAGE == DcpSettings::VoiceLanguage &&
              DCP_GPU_FEATURE_UNLOCK_GALLERY == DcpSettings::UnlockGallery &&
              DCP_GPU_FEATURE_BOSS_BATTLE == DcpSettings::BossBattle &&
              DCP_GPU_FEATURE_ADVANCED_CAMERA == DcpSettings::AdvancedCamera &&
              DCP_GPU_FEATURE_AI_COMPANION_COOKING == DcpSettings::AiCompanionCooking &&
              DCP_GPU_FEATURE_STOP_COOKING_TIMER == DcpSettings::StopCookingTimer);

static void StartWindow(const std::string& title, s32 width, s32 height) {
    g_window_thread = std::thread([title, width, height] {
        Common::SetCurrentThreadName("dcp:window");
        auto* window = new Frontend::WindowSDL(width, height, title.c_str(),
                                               Frontend::GraphicsApiFor(DcpRenderer::Active()));
        {
            std::scoped_lock lock{g_window_mutex};
            g_window = window;
            g_window_ready = true;
        }
        g_window_cv.notify_all();
        while (window->PollEvents()) {
            SDL_Delay(2);
        }
        dcp_startup_phase("runtime window closed");
        dcp_startup_exit_report();
        LOG_INFO(Frontend, "Window closed by user");
        runtime_exit_step();
        runtime_log_mark_clean_exit();
        runtime_log_finalize();
        runtime_log_flush();
        dcp_startup_phase("process exit");
        std::_Exit(0);
    });
    g_window_thread.detach();
    {
        std::unique_lock lock{g_window_mutex};
        g_window_cv.wait(lock, [] { return g_window_ready; });
    }
}

extern "C" void dcpgpu_headless_stats(DcpHeadlessStats* out) {
    const auto& stats = VideoCore::NullRendererStats();
    *out = {stats.flips.load(), stats.blank_flips.load(), stats.draws.load(), stats.dispatches.load(),
            stats.width.load(), stats.height.load()};
}

extern "C" int dcpgpu_init(const DcpGpuConfig* config) {
    std::printf("GPU: %s\n", kVideoCoreCapabilityIdentity);
    {
        std::scoped_lock lock{g_last_error_mutex};
        g_last_error.clear();
    }
    DcpSettings::Load(config->settings_file);
    DcpSettings::Get().features = config->features;
    if (!config->headless) SelectRenderer();
    const std::string user_dir = config->user_dir;
    Common::FS::SetUserDir(std::filesystem::path(std::u8string(user_dir.begin(), user_dir.end())));
    g_sdk_version = config->sdk_version;
    Core::Emulator::FillElfInfo(*config);
    if (config->headless) {
        std::printf("Renderer: headless, Null renderer (nothing is drawn or shown)\n");
    } else {
        StartWindow(config->title ? config->title : "Dragon's Crown Pro", config->width, config->height);
    }
    Core::Loader::SymbolsResolver resolver;
    // GnmDriver creates the presenter that the VideoOut present thread uses.
    try {
        Libraries::GnmDriver::RegisterLib(&resolver);
        Libraries::VideoOut::RegisterLib(&resolver);
    } catch (const std::exception& error) {
        {
            std::scoped_lock lock{g_last_error_mutex};
            g_last_error = error.what();
        }
        std::printf("GPU: initialization failed cleanly: %s\n", error.what());
        std::fflush(stdout);
        return -1;
    }
    DCP_GPU_MILESTONE("Complete GPU runtime initialized");
    return 0;
}

namespace Libraries::Kernel { void StartKernelService(); }
extern "C" void dcpgpu_register_kernel(void) {
    Libraries::Kernel::StartKernelService();
    Core::Loader::SymbolsResolver resolver;
    Libraries::Kernel::RegisterEventQueue(&resolver);
}

extern "C" uintptr_t dcpgpu_resolve(const char* scoped_nid) {
    const char* hash = std::strchr(scoped_nid, '#');
    const size_t length = hash ? size_t(hash - scoped_nid) : std::strlen(scoped_nid);
    for (const auto& symbol : g_symbols) {
        if (symbol.nid.size() == length && !std::memcmp(symbol.nid.data(), scoped_nid, length)) {
            return uintptr_t(symbol.address);
        }
    }
    return 0;
}

extern "C" int dcpgpu_handle_fault(void* ucontext, void* address) {
    return Core::Signals::Instance()->DispatchAccessViolation(ucontext, address) ? 1 : 0;
}

extern "C" unsigned dcpgpu_symbol_count(void) {
    return unsigned(g_symbols.size());
}

// Kernel service thread: runs boost::asio timers for equeue timer events.
namespace Libraries::Kernel {
boost::asio::io_context io_context;
static std::mutex m_asio_req;
static std::condition_variable_any cv_asio_req;
static std::atomic<u32> asio_requests;
static std::jthread service_thread;

void KernelSignalRequest() {
    std::unique_lock lock{m_asio_req};
    ++asio_requests;
    cv_asio_req.notify_one();
}

static void KernelServiceThread(std::stop_token stoken) {
    Common::SetCurrentThreadName("dcp:kernel_service");
    while (!stoken.stop_requested()) {
        {
            std::unique_lock lock{m_asio_req};
            cv_asio_req.wait(lock, stoken, [] { return asio_requests != 0; });
        }
        if (stoken.stop_requested()) break;
        io_context.run();
        io_context.restart();
        asio_requests = 0;
    }
}

void StartKernelService() {
    service_thread = std::jthread{KernelServiceThread};
}

int* PS4_SYSV_ABI __Error() {
    return runtime_errno();
}
} // namespace Libraries::Kernel

// RenderDoc capture hooks: not used by the port.
namespace VideoCore {
void LoadRenderDoc() {}
void StartCapture() {}
void EndCapture() {}
void TriggerCapture() {}
void SetOutputDir(const std::filesystem::path&, const std::string&) {}
bool IsRenderDocLoaded() { return false; }
void RequestScreenshot(ScreenshotRequest) {}
u32 ConsumeGameOnlyScreenshotRequests() { return 0; }
u32 ConsumeWithOverlaysScreenshotRequests() { return 0; }
ScreenshotRequests ConsumeScreenshotRequests() { return {}; }
} // namespace VideoCore

extern "C" int dcpgpu_overlay_captures_input(void) {
    return DcpOverlay::CapturesInput() ? 1 : 0;
}

extern "C" int dcpgpu_controller_rumble(void) {
    return DcpSettings::Get().controller_rumble ? 1 : 0;
}

extern "C" void dcpgpu_set_controller_rumble(int enabled) {
    DcpSettings::Get().controller_rumble = enabled != 0;
}

extern "C" int dcpgpu_nintendo_controls(void) {
    return DcpSettings::Get().nintendo_controls ? 1 : 0;
}

extern "C" void dcpgpu_set_nintendo_controls(int enabled) {
    DcpSettings::Get().nintendo_controls = enabled != 0;
}

extern "C" void dcpgpu_set_feature(uint32_t feature, int available) {
    if (available) DcpSettings::Get().features.fetch_or(feature);
    else DcpSettings::Get().features.fetch_and(~feature);
}

extern "C" int dcpgpu_camera_mode(void) {
    return DcpSettings::Get().camera_mode.load(std::memory_order_relaxed);
}

extern "C" int dcpgpu_camera_zoom(void) {
    return DcpSettings::Get().camera_zoom.load(std::memory_order_relaxed);
}

extern "C" int dcpgpu_controller_exit_shortcut(void) {
    return DcpSettings::Get().controller_exit_shortcut ? 1 : 0;
}

extern "C" int dcpgpu_native_frames_target(void) {
    const auto& settings = DcpSettings::Get();
    return DcpFramePacing::NativeFramesPerTick(settings.frame_rate.load(), settings.vsync.load(),
                                               settings.display_refresh_hz.load());
}

extern "C" int dcpgpu_native_frames_allowed(void) {
    return DcpFramePacing::PresentsNativeFrames() ? dcpgpu_native_frames_target() : 1;
}

extern "C" int dcpgpu_vsync_enabled(void) {
    return DcpSettings::Get().vsync.load() ? 1 : 0;
}

extern "C" void dcpgpu_native_frames_activate(int frames_per_tick) {
    DcpFramePacing::g_native_frames = std::clamp(frames_per_tick, 1, DcpFramePacing::kMaxNativeFramesPerTick);
}

extern "C" int dcpgpu_latency_trace_enabled(void) {
    return DcpLatencyTrace::enabled ? 1 : 0;
}

extern "C" uint64_t dcpgpu_latency_press_ns(void) {
    return DcpLatencyTrace::press_ns.load(std::memory_order_relaxed);
}

extern "C" int dcpgpu_request_close(void) {
    if (!g_window || !g_window->RequestClose()) return 0;
    std::printf("Exit Game: host exit scheduled\n");
    return 1;
}

extern "C" int dcpgpu_text_input_begin(const char* initial, const char* prompt) {
    if (!g_window) return 0;
    g_window->BeginTextInput(initial ? initial : "", prompt ? prompt : "Text");
    return 1;
}

extern "C" int dcpgpu_choice_begin(const char* title, const char* const* items, const char* const* images,
                                    int count, int focus) {
    if (!g_window || count <= 0) return 0;
    // Pictures are decoded here, on the game's thread, before the list is shown.
    std::vector<DcpPng::Image> pictures(count);
    for (int i = 0; images && i < count; ++i) {
        if (images[i] && !DcpPng::LoadRgba(images[i], pictures[i])) {
            LOG_WARNING(Lib_SaveDataDialog, "save list: no picture from {}", images[i]);
        }
    }
    DcpOverlay::BeginChoice(title ? title : "", std::vector<std::string>(items, items + count),
                             std::move(pictures), focus);
    return 1;
}

extern "C" int dcpgpu_choice_poll(void) {
    DcpOverlay::PollChoiceInput(); // the game polls the dialog; the list reads the pad here too
    return DcpOverlay::PollChoice();
}

extern "C" void dcpgpu_choice_set_input(uint32_t (*buttons)(void)) {
    DcpOverlay::SetChoiceInput(buttons);
}

extern "C" int dcpgpu_text_input_poll(char* out, uint64_t size) {
    if (!g_window) return 2;
    std::string text;
    const int state = g_window->PollTextInput(text);
    if (size) {
        const size_t n = std::min<size_t>(text.size(), size - 1);
        std::memcpy(out, text.data(), n);
        out[n] = 0;
    }
    return state;
}

extern "C" void dcpgpu_render_size(int* width, int* height) {
    const auto& settings = DcpSettings::Get();
    if (width) *width = settings.image_width.load(std::memory_order_relaxed);
    if (height) *height = settings.image_height.load(std::memory_order_relaxed);
}

extern "C" void dcpgpu_set_diag_dir(const char* dir, const char* session_log_path) {
    Vulkan::PixelDiag::SetOutputDirectory(dir, session_log_path);
}

extern "C" void dcpgpu_diag_counters(DcpGpuDiagCounters* out) {
    if (!out) return;
    const auto c = Vulkan::PixelDiag::GetCounters();
    out->draw_calls = c.draw_calls;
    out->shaders_translated = c.shaders_translated;
    out->pipelines_created = c.pipelines_created;
    out->texture_uploads = c.texture_uploads;
    out->bc_uploads = c.bc_uploads;
    out->guest_non_black_samples = c.guest_non_black_samples;
    out->final_non_black_samples = c.final_non_black_samples;
    out->pixel_diag_enabled = Vulkan::PixelDiag::Enabled() ? 1 : 0;
}
