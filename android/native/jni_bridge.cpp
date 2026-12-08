// SPDX-License-Identifier: GPL-2.0-or-later
// JNI entry points of libdcp_android.so for the development launcher (NativeBridge.java).
#include <jni.h>

#include <android/native_window_jni.h>
#include <setjmp.h>
#include <signal.h>
#include <string.h>
#include <unistd.h>

#include <array>
#include <atomic>
#include <chrono>
#include <string>
#include <vector>

#include "crypto_portable.h"
#include "dcp_android_log.h"
#include "dcp_touchscreen.h"
#include "device_probe.h"
#include "game_import.h"
#include "game_surface.h"
#include "guest_cpu.h"
#include "guest_selftest.h"
#include "install_benchmark.h"
#include "install_session.h"
#include "runtime_memory_selftest.h"
#include "runtime_pad_android.h"
#include "vulkan_driver.h"
#include "vulkan_probe.h"
#include "vulkan_smoke.h"
#ifdef DCP_ANDROID_GPU
#include "dcp_present.h"
#include "dcpgpu.h"
// runtime_memory.c: set around a speculative guest read of the renderer.
extern "C" __thread sigjmp_buf* runtime_fault_recover;
#endif

#ifndef DCP_ANDROID_VERSION
#error DCP_ANDROID_VERSION comes from the project VERSION (android/native/CMakeLists.txt)
#endif

// tools/build-android.ps1 writes this header before every build; BuildConfig.DCP_BUILD_FINGERPRINT holds the same value.
#if __has_include("dcp_build_fingerprint.h")
#include "dcp_build_fingerprint.h"
#endif
#ifndef DCP_BUILD_FINGERPRINT
#define DCP_BUILD_FINGERPRINT "unknown"
#endif

namespace {

#if defined(__aarch64__)
constexpr const char* kAbi = "arm64-v8a";
#elif defined(__x86_64__)
constexpr const char* kAbi = "x86_64";
#else
constexpr const char* kAbi = "unknown";
#endif

std::string String(JNIEnv* env, jstring text) {
    if (!text) return {};
    const char* chars = env->GetStringUTFChars(text, nullptr);
    std::string value = chars ? chars : "";
    if (chars) env->ReleaseStringUTFChars(text, chars);
    return value;
}

jstring Java(JNIEnv* env, const std::string& text) { return env->NewStringUTF(text.c_str()); }

// --- fault logging ---------------------------------------------------------------------------------------------

constexpr int kSignals[] = {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT, SIGTRAP};
struct sigaction g_previous[32];

size_t FormatHex(char* out, uint64_t value) {
    static const char digits[] = "0123456789abcdef";
    char tmp[16];
    size_t n = 0;
    do {
        tmp[n++] = digits[value & 15];
        value >>= 4;
    } while (value);
    out[0] = '0';
    out[1] = 'x';
    for (size_t i = 0; i < n; ++i) out[2 + i] = tmp[n - 1 - i];
    return n + 2;
}

void OnFault(int sig, siginfo_t* info, void* context) {
    if (guest_cpu_signal(sig, info, context)) return;
#ifdef DCP_ANDROID_GPU
    // As the desktop loader: GPU page tracking first, then the renderer's own recovery point (host frames only).
    if (sig == SIGSEGV && info && dcp_game_gpu_active() && dcpgpu_handle_fault(context, info->si_addr)) return;
    if ((sig == SIGSEGV || sig == SIGBUS) && runtime_fault_recover) {
        sigjmp_buf* recover = runtime_fault_recover;
        runtime_fault_recover = nullptr;
        sigset_t unblock;
        sigemptyset(&unblock);
        sigaddset(&unblock, sig);
        pthread_sigmask(SIG_UNBLOCK, &unblock, nullptr);
        siglongjmp(*recover, 1);
    }
#endif
    char line[160];
    size_t n = 0;
    const char head[] = "\nFATAL signal ";
    memcpy(line, head, sizeof(head) - 1);
    n += sizeof(head) - 1;
    n += FormatHex(line + n, (uint64_t)sig);
    const char addr[] = " address ";
    memcpy(line + n, addr, sizeof(addr) - 1);
    n += sizeof(addr) - 1;
    n += FormatHex(line + n, info ? (uint64_t)(uintptr_t)info->si_addr : 0);
    if (context) {
        const char pc[] = " pc ";
        memcpy(line + n, pc, sizeof(pc) - 1);
        n += sizeof(pc) - 1;
#if defined(__aarch64__)
        n += FormatHex(line + n, static_cast<ucontext_t*>(context)->uc_mcontext.pc);
#elif defined(__x86_64__)
        n += FormatHex(line + n, static_cast<uint64_t>(static_cast<ucontext_t*>(context)->uc_mcontext.gregs[REG_RIP]));
#endif
    }
    line[n++] = '\n';
    dcp_log_signal_safe(line, n);
    char guest_info[384];
    const size_t gn = dcp_game_boot_describe_fault(sig, info, context, guest_info, sizeof(guest_info));
    if (gn > 0) dcp_log_signal_safe(guest_info, gn);

    struct sigaction& previous = g_previous[sig];
    if (previous.sa_flags & SA_SIGINFO) {
        if (previous.sa_sigaction) previous.sa_sigaction(sig, info, context);
        return;
    }
    if (previous.sa_handler == SIG_IGN) return;
    if (previous.sa_handler == SIG_DFL || !previous.sa_handler) {
        signal(sig, SIG_DFL);
        raise(sig);
        return;
    }
    previous.sa_handler(sig);
}

void InstallFaultLogging() {
    struct sigaction action {};
    action.sa_sigaction = OnFault;
    action.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigemptyset(&action.sa_mask);
    for (int sig : kSignals) {
#ifdef DCP_ANDROID_GPU
        // Page tracking faults run renderer code that needs more than bionic's small signal stack.
        action.sa_flags = sig == SIGSEGV ? SA_SIGINFO : SA_SIGINFO | SA_ONSTACK;
#endif
        sigaction(sig, &action, &g_previous[sig]);
    }
}

// --- game installation ------------------------------------------------------------------------------------------

std::atomic<bool> g_install_cancel {false};

// Forwards the installer's reports to NativeBridge.InstallListener on the installing thread.
class InstallListener {
public:
    InstallListener(JNIEnv* env, jobject listener) : env_(env), listener_(listener) {
        jclass type = listener ? env->GetObjectClass(listener) : nullptr;
        if (!type) return;
        stage_ = env->GetMethodID(type, "stage", "(ILjava/lang/String;)V");
        source_ = env->GetMethodID(type, "source", "(Ljava/lang/String;)V");
        file_ = env->GetMethodID(type, "file", "(Ljava/lang/String;)V");
        progress_ = env->GetMethodID(type, "progress", "(JJ)V");
        env->DeleteLocalRef(type);
        if (env->ExceptionCheck()) {
            env->ExceptionClear();
            listener_ = nullptr;
            dcp_log("install: the progress listener is incomplete; progress is logged only");
        }
    }

    void Stage(int number, const std::string& name) { Call(stage_, number, name); }
    void Source(const std::string& text) { CallText(source_, text); }
    void File(const std::string& path) { CallText(file_, path); }
    // At most four calls a second, and always the last one: extraction reports a chunk every few milliseconds.
    void Progress(uint64_t done, uint64_t total) {
        if (!listener_) return;
        const auto now = std::chrono::steady_clock::now();
        if (done < total && now - last_progress_ < std::chrono::milliseconds(250)) return;
        last_progress_ = now;
        env_->CallVoidMethod(listener_, progress_, static_cast<jlong>(done), static_cast<jlong>(total));
        Clear();
    }

private:
    void Call(jmethodID method, int number, const std::string& text) {
        if (!listener_) return;
        jstring value = Java(env_, text);
        env_->CallVoidMethod(listener_, method, static_cast<jint>(number), value);
        env_->DeleteLocalRef(value);
        Clear();
    }
    void CallText(jmethodID method, const std::string& text) {
        if (!listener_) return;
        jstring value = Java(env_, text);
        env_->CallVoidMethod(listener_, method, value);
        env_->DeleteLocalRef(value);
        Clear();
    }
    void Clear() {
        if (env_->ExceptionCheck()) {
            env_->ExceptionClear();
            dcp_log("install: the progress listener threw; continuing");
        }
    }

    JNIEnv* env_;
    jobject listener_;
    jmethodID stage_ = nullptr, source_ = nullptr, file_ = nullptr, progress_ = nullptr;
    std::chrono::steady_clock::time_point last_progress_{};
};

const char* OutcomeName(const dcp::android::InstallOutcome& outcome) {
    if (outcome.status == dcp::InstallStatus::kUpToDate) return "already installed";
    if (outcome.ok()) return "installed";
    return outcome.status == dcp::InstallStatus::kCancelled ? "cancelled" : "failed";
}

} // namespace

extern "C" {

JNIEXPORT jstring JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativeInit(JNIEnv* env, jclass, jstring log_file) {
    const std::string path = String(env, log_file);
    if (dcp_log_attach(path.c_str()) != 0) dcp_log("cannot append to the session log %s", path.c_str());
    static bool started = false;
    if (!started) {
        started = true;
        dcp_log_capture_stdio();
        InstallFaultLogging();
    }
    dcp_log("native library: Dragon's Crown Pro PC %s (Android %s, experimental), build %s, pid %d", DCP_ANDROID_VERSION,
            kAbi, DCP_BUILD_FINGERPRINT, static_cast<int>(getpid()));
    dcp_log("guest CPU backend: %s", guest_cpu_backend_name());
    return Java(env, dcp_log_path());
}

JNIEXPORT jstring JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativeBuildFingerprint(JNIEnv* env, jclass) {
    return Java(env, DCP_BUILD_FINGERPRINT);
}

JNIEXPORT void JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativeLog(JNIEnv* env, jclass, jstring text) {
    dcp_log_block(String(env, text).c_str());
}

JNIEXPORT jstring JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativeBuildInfo(JNIEnv* env, jclass) {
    std::string text = std::string("version: ") + DCP_ANDROID_VERSION + "\nbuild: " + DCP_BUILD_FINGERPRINT +
                       "\nnative abi: " + kAbi + "\nguest CPU backend: " + guest_cpu_backend_name() + "\n";
#ifdef DCP_FEX_COMMIT
    text += std::string("FEXCore: ") + DCP_FEX_COMMIT + "\n";
#elif defined(__x86_64__)
    text += "FEXCore: not used (x86-64 development package: guest code runs natively)\n";
#else
    text += "FEXCore: not built into this package\n";
#endif
    return Java(env, text);
}

JNIEXPORT jstring JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativeDeviceReport(JNIEnv* env, jclass,
                                                                                            jstring storage_dir) {
    dcp_log("device probe: begin");
    DcpDeviceFacts facts;
    dcp_device_probe(&facts);
    std::vector<char> text(8192);
    dcp_device_report(&facts, String(env, storage_dir).c_str(), text.data(), text.size());
    dcp_log_block(text.data());
    return Java(env, text.data());
}

JNIEXPORT jstring JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativeCpuStatus(JNIEnv* env, jclass) {
    char error[256] = "";
    dcp_log("guest CPU init (%s): begin", guest_cpu_backend_name());
    const int result = guest_cpu_init(error, sizeof(error));
    std::string text = std::string(guest_cpu_backend_name()) + ": " + (result == 0 ? "initialized" : error);
    dcp_log("guest CPU init: %s", text.c_str());
    return Java(env, text);
}

JNIEXPORT jstring JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativeRunSelfTest(JNIEnv* env, jclass) {
    std::vector<char> report(16384);
    GuestSelfTestSummary summary {};
    dcp_log("guest CPU self-test (%s): begin", guest_cpu_backend_name());
    const int failed = guest_selftest_run(report.data(), report.size(), &summary);
    dcp_log("guest CPU self-test (%s): %s", guest_cpu_backend_name(), failed < 0 ? "not run" : "finished");
    dcp_log_block(report.data());
    guest_cpu_thread_exit();
    return Java(env, report.data());
}

JNIEXPORT jobjectArray JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativeVulkanProbe(JNIEnv* env, jclass) {
    std::vector<char> report(65536);
    char status[256] = "";
    dcp_log("Vulkan probe: begin");
    dcp_vulkan_probe(report.data(), report.size(), status, sizeof(status));
    dcp_log("Vulkan: %s", status);
    dcp_log_block(report.data());
    jobjectArray result = env->NewObjectArray(2, env->FindClass("java/lang/String"), nullptr);
    env->SetObjectArrayElement(result, 0, Java(env, status));
    env->SetObjectArrayElement(result, 1, Java(env, report.data()));
    return result;
}

JNIEXPORT jstring JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativeVulkanDriver(
    JNIEnv* env, jclass, jstring request, jstring hook_dir, jobjectArray bundled, jstring generations,
    jobjectArray imported) {
    // {directory, library, name, error}
    const auto fields = [env](jobjectArray array) {
        std::array<std::string, 4> out;
        for (jsize i = 0; i < 4; ++i) {
            const auto item = static_cast<jstring>(env->GetObjectArrayElement(array, i));
            out[i] = String(env, item);
            env->DeleteLocalRef(item);
        }
        return out;
    };
    const auto ours = fields(bundled);
    const auto theirs = fields(imported);
    const dcp_driver_package bundled_package{ours[0].c_str(), ours[1].c_str(), ours[2].c_str(), ours[3].c_str()};
    const dcp_driver_package imported_package{theirs[0].c_str(), theirs[1].c_str(), theirs[2].c_str(),
                                              theirs[3].c_str()};
    char message[512] = "";
    const int result = dcp_vulkan_driver_configure(String(env, request).c_str(), String(env, hook_dir).c_str(),
                                                   &bundled_package, String(env, generations).c_str(),
                                                   &imported_package, message, sizeof(message));
    return Java(env, (std::string(result == 0 ? "" : "NOT APPLIED: ") + message).c_str());
}

JNIEXPORT jstring JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativeVulkanDriverReport(JNIEnv* env, jclass) {
    char report[2048] = "";
    dcp_vulkan_driver_describe(report, sizeof(report));
    return Java(env, report);
}

JNIEXPORT jboolean JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativePadKey(JNIEnv*, jclass, jint keycode,
                                                                                      jboolean down) {
    return runtime_pad_android_key(keycode, down ? 1 : 0) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativePadAxes(JNIEnv*, jclass, jfloat lx, jfloat ly,
                                                                                   jfloat rx, jfloat ry, jfloat l2,
                                                                                   jfloat r2, jfloat hat_x,
                                                                                   jfloat hat_y) {
    runtime_pad_android_axes(lx, ly, rx, ry, l2, r2, hat_x, hat_y);
}

JNIEXPORT void JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativePadConnected(JNIEnv*, jclass,
                                                                                        jboolean connected) {
    runtime_pad_android_connected(connected ? 1 : 0);
}

JNIEXPORT void JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativePadVirtual(JNIEnv*, jclass, jint buttons,
                                                                                      jint touchpad, jint lx, jint ly,
                                                                                      jint rx, jint ry, jint l2,
                                                                                      jint r2) {
    // DEBUG_SAULO: the first state changes that reach JNI, to tell a Java-side loss from a native one.
    static std::atomic<int> debug_saulo_lines {0};
    static std::atomic<int> debug_saulo_last {-1};
    const int debug_saulo_key = buttons ^ (touchpad << 24) ^ ((lx >= 0) << 28) ^ ((rx >= 0) << 29);
    if (debug_saulo_last.exchange(debug_saulo_key) != debug_saulo_key && debug_saulo_lines.fetch_add(1) < 24)
        dcp_log("DEBUG_SAULO pad jni: buttons=%#x touchpad=%d left=%d,%d right=%d,%d l2=%d r2=%d", buttons, touchpad, lx,
                ly, rx, ry, l2, r2);
    runtime_pad_android_virtual(static_cast<uint32_t>(buttons), touchpad, lx, ly, rx, ry, l2, r2);
}

JNIEXPORT void JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativePadVirtualEnabled(JNIEnv*, jclass,
                                                                                             jboolean enabled) {
    runtime_pad_android_virtual_enabled(enabled ? 1 : 0);
}

JNIEXPORT void JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativePadRelease(JNIEnv*, jclass) {
    runtime_pad_android_release();
}

// The game picture inside the surface, as the presenter last drew it (the desktop's GameTouchArea).
static DcpTouchArea GameTouchArea() {
#ifdef DCP_ANDROID_GPU
    const auto& progress = DcpPresent::g_progress;
    const DcpPresent::Size origin = DcpPresent::Unpack(progress.destination_origin.load(std::memory_order_relaxed));
    const DcpPresent::Size size = DcpPresent::Unpack(progress.destination_size.load(std::memory_order_relaxed));
    const DcpPresent::Size surface = DcpPresent::Unpack(progress.destination_surface.load(std::memory_order_relaxed));
    return dcp_touch_area_from_pixels(int(origin.width), int(origin.height), int(size.width), int(size.height),
                                      int(surface.width), int(surface.height));
#else
    return dcp_touch_area_from_pixels(0, 0, 0, 0, 0, 0);
#endif
}

// Actions are NativeBridge.TOUCH_*.
JNIEXPORT void JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativePadTouch(JNIEnv*, jclass, jint action,
                                                                                    jint finger, jfloat x, jfloat y,
                                                                                    jlong time_ns) {
    DcpTouchscreen* const screen = dcp_touchscreen_global();
    const uint64_t id = static_cast<uint64_t>(finger);
    const uint64_t time = static_cast<uint64_t>(time_ns);
    switch (action) {
    case 0: dcp_touchscreen_down(screen, id, GameTouchArea(), x, y, time); break;
    case 1: dcp_touchscreen_motion(screen, id, GameTouchArea(), x, y); break;
    case 2: dcp_touchscreen_up(screen, id, GameTouchArea(), x, y, time); break;
    case 3: dcp_touchscreen_cancel(screen, id); break;
    default: dcp_touchscreen_release_all(screen); break;
    }
}

JNIEXPORT jstring JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativeGameCheck(JNIEnv* env, jclass,
                                                                                         jstring game_dir) {
    std::vector<char> report(4096);
    dcp_game_check(String(env, game_dir).c_str(), report.data(), report.size());
    dcp_log_block(report.data());
    return Java(env, report.data());
}

static void MemoryProgress(const char* line) { dcp_log("memory self-test: %s", line); }

JNIEXPORT jstring JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativeMemorySelfTest(JNIEnv* env, jclass) {
    std::vector<char> report(16384);
    MemorySelfTestSummary summary {};
    dcp_log("guest memory self-test: begin");
    runtime_memory_selftest_run(report.data(), report.size(), &summary, nullptr, MemoryProgress, 1);
    dcp_log("guest memory self-test: %u passed, %u failed, %u skipped", summary.passed, summary.failed, summary.skipped);
    return Java(env, report.data());
}

JNIEXPORT jstring JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativeGameLoadCheck(JNIEnv* env, jclass,
                                                                                             jstring game_dir) {
    std::vector<char> report(16384);
    dcp_log("game loader check: begin (game code is never executed)");
    const int result = dcp_game_load_check(String(env, game_dir).c_str(), report.data(), report.size());
    dcp_log("game loader check: %s", result == 0 ? "passed" : "stopped");
    dcp_log_block(report.data());
    return Java(env, report.data());
}

JNIEXPORT jstring JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativeGameBoot(JNIEnv* env, jclass,
                                                                                        jstring game_dir) {
    std::vector<char> report(32768);
    dcp_log("game boot: begin (%s)", guest_cpu_backend_name());
    const int result = dcp_game_boot(String(env, game_dir).c_str(), report.data(), report.size());
    dcp_log("game boot: finished (status %d)", result);
    dcp_log_block(report.data());
    return Java(env, report.data());
}

JNIEXPORT jboolean JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativeGameSurface(JNIEnv* env, jclass,
                                                                                            jobject surface) {
    ANativeWindow* window = surface ? ANativeWindow_fromSurface(env, surface) : nullptr;
    const int result = dcp_game_surface_set(window);
    if (window) ANativeWindow_release(window); // the registry holds its own reference
    return result == 0 ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativeGameSurfaceVisible(JNIEnv*, jclass,
                                                                                               jboolean visible) {
    dcp_game_surface_set_visible(visible ? 1 : 0);
}

JNIEXPORT jlong JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativeGameFrames(JNIEnv*, jclass) {
#ifdef DCP_ANDROID_GPU
    if (dcp_game_gpu_active()) {
        DcpPresentCounts counts;
        dcpgpu_present_counts(&counts);
        return static_cast<jlong>(counts.shown);
    }
#endif
    return 0;
}

JNIEXPORT void JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativeCancelGameBoot(JNIEnv*, jclass) {
    dcp_log("game boot: cancel requested");
    dcp_game_boot_cancel();
}

JNIEXPORT jobjectArray JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativeInstallGame(
    JNIEnv* env, jclass, jint fd, jstring name, jstring source, jstring game_dir, jboolean prepared, jboolean reinstall,
    jobject listener) {
    g_install_cancel = false;
    dcp::android::InstallRequest request;
    request.fd = fd;
    request.name = String(env, name);
    request.source = String(env, source);
    request.game_dir = String(env, game_dir);
    request.prepared = prepared == JNI_TRUE;
    request.reinstall = reinstall == JNI_TRUE;
    request.heartbeat_seconds = 10;
    const dcp::crypto::AesEngine engine = dcp::crypto::ActiveAesEngine();
    const bool aes_ok = dcp::crypto::AesKnownAnswer();
    request.environment = std::string("build ") + DCP_BUILD_FINGERPRINT + "; crypto " +
                          dcp::crypto::AesEngineName(engine) + (aes_ok ? "" : " (known answer FAILED)") + ", " +
                          (dcp::crypto::CompiledOptimized() ? "optimized" : "NOT optimized");
    dcp_log("install: begin (%s); AES engine %s, known answer %s", fd >= 0 ? "package document" : "folder copy",
            dcp::crypto::AesEngineName(engine), aes_ok ? "ok" : "FAILED");

    InstallListener forward(env, listener);
    dcp::android::InstallObserver observer;
    observer.stage = [&](dcp::android::Stage stage, const std::string& phase) {
        forward.Stage(static_cast<int>(stage), dcp::android::StageName(stage) + (phase.empty() ? "" : " - " + phase));
    };
    observer.source = [&](const dcp::android::SourceInfo& info) { forward.Source(dcp::android::SourceSummary(info)); };
    observer.file = [&](const std::string& path) { forward.File(path); };
    observer.progress = [&](uint64_t done, uint64_t total) {
        forward.Progress(done, total);
        return !g_install_cancel.load();
    };
    observer.log = [](const std::string& line) { dcp_log_block(line.c_str()); };

    dcp::android::InstallOutcome outcome;
    if (!aes_ok) {
        outcome.status = dcp::InstallStatus::kReadFailed;
        outcome.report = "install failed: the AES engine failed its known-answer test; nothing was written\n";
    } else {
        outcome = dcp::android::RunInstall(request, observer);
    }
    dcp_log("install: %s", OutcomeName(outcome));
    dcp_log_block(outcome.report.c_str());
    jobjectArray result = env->NewObjectArray(3, env->FindClass("java/lang/String"), nullptr);
    env->SetObjectArrayElement(result, 0, Java(env, OutcomeName(outcome)));
    env->SetObjectArrayElement(result, 1, Java(env, outcome.report));
    env->SetObjectArrayElement(result, 2, Java(env, dcp::android::SourceSummary(outcome.source)));
    return result;
}

JNIEXPORT void JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativeCancelInstall(JNIEnv*, jclass) {
    g_install_cancel = true;
}

JNIEXPORT jstring JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativeInstalledGameInfo(JNIEnv* env, jclass,
                                                                                                 jstring game_dir) {
    const std::string text = dcp::android::InstalledGameInfo(String(env, game_dir));
    dcp_log_block(text.c_str());
    return Java(env, text);
}

JNIEXPORT jstring JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativeStorageBenchmark(JNIEnv* env, jclass,
                                                                                                jstring game_dir) {
    g_install_cancel = false;
    dcp::android::StorageBenchmarkRequest request;
    request.game_dir = String(env, game_dir);
    request.total_bytes = dcp::android::kDefaultBenchmarkBytes;
    request.legacy_probe_bytes = 1ull << 20;
    request.cancelled = [] { return g_install_cancel.load(); };
    request.log = [](const std::string& line) { dcp_log_block(line.c_str()); };
    const dcp::android::StorageBenchmarkResult result = dcp::android::RunStorageBenchmark(request);
    return Java(env, result.report);
}

JNIEXPORT jstring JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativePkgBenchmark(JNIEnv* env, jclass, jint fd,
                                                                                            jstring name,
                                                                                            jstring game_dir) {
    g_install_cancel = false;
    dcp::android::PkgBenchmarkRequest request;
    request.fd = fd;
    request.name = String(env, name);
    request.game_dir = String(env, game_dir);
    request.max_bytes = dcp::android::kDefaultBenchmarkBytes;
    request.cancelled = [] { return g_install_cancel.load(); };
    request.log = [](const std::string& line) { dcp_log_block(line.c_str()); };
    const dcp::android::PkgBenchmarkResult result = dcp::android::RunPkgExtractionBenchmark(request);
    return Java(env, result.report);
}

JNIEXPORT jboolean JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativeSmokeStart(JNIEnv*, jclass) {
    return dcp_vulkan_smoke_start() == 0 ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativeSmokeWindow(JNIEnv* env, jclass,
                                                                                           jobject surface) {
    ANativeWindow* window = surface ? ANativeWindow_fromSurface(env, surface) : nullptr;
    const int result = dcp_vulkan_smoke_set_window(window);
    if (window) ANativeWindow_release(window); // the smoke test holds its own reference
    return result == 0 ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativeSmokeVisible(JNIEnv*, jclass,
                                                                                        jboolean visible) {
    dcp_vulkan_smoke_set_visible(visible ? 1 : 0);
}

JNIEXPORT jstring JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativeSmokeStatus(JNIEnv* env, jclass) {
    char status[2048];
    const int done = dcp_vulkan_smoke_status(status, sizeof(status));
    return Java(env, (std::string(done ? "done\n" : "running\n") + status).c_str());
}

JNIEXPORT jstring JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativeSmokeStop(JNIEnv* env, jclass) {
    char result[2048];
    dcp_vulkan_smoke_stop(result, sizeof(result));
    return Java(env, result);
}

} // extern "C"
