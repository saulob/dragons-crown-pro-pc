// SPDX-License-Identifier: GPL-2.0-or-later
// JNI entry points of libdcp_android.so for the development launcher (NativeBridge.java).
#include <jni.h>

#include <android/native_window_jni.h>
#include <dlfcn.h>
#include <elf.h>
#include <link.h>
#include <setjmp.h>
#include <signal.h>
#include <string.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include <openssl/opensslv.h>

#include "aaudio_sink.h"
#include "crypto.h"
#include "dcp_android_log.h"
#include "dcp_touchscreen.h"
#include "device_probe.h"
#include "game_import.h"
#include "game_storage.h"
#include "game_surface.h"
#include "guest_cpu.h"
#include "guest_selftest.h"
#include "install_benchmark.h"
#include "install_session.h"
#include "net/online_version.h"
#include "runtime_memory_selftest.h"
#include "runtime_pad_android.h"
#include "vulkan_driver.h"
#include "vulkan_probe.h"
#include "vulkan_smoke.h"
#ifdef DCP_ANDROID_GPU
#include "dcp_present.h"
#include "dcp_ultrawide_sides.h"
#include "comms_session.h"
#include "dcpgpu.h"
#include "game_process.h"
// runtime_memory.c: set around a speculative guest read of the renderer.
extern "C" __thread sigjmp_buf* runtime_fault_recover;
extern "C" int runtime_online_play_enabled(void);
#endif

// tools/build-android.ps1 writes this header before every build; BuildConfig.DCP_BUILD_FINGERPRINT holds the same value.
#if __has_include("dcp_build_fingerprint.h")
#include "dcp_build_fingerprint.h"
#endif
#ifndef DCP_BUILD_FINGERPRINT
#define DCP_BUILD_FINGERPRINT "unknown"
#endif

namespace {

struct BuildIdSearch {
    const void* base;
    std::string hex;
};

// The GNU build-id of this library, as tombstones and ndk-stack name it, so a log without a tombstone can be symbolicated.
std::string LibraryBuildId() {
    Dl_info self{};
    if (!dladdr(reinterpret_cast<void*>(&LibraryBuildId), &self) || !self.dli_fbase) return "unknown";
    BuildIdSearch search{self.dli_fbase, {}};
    dl_iterate_phdr(
        [](dl_phdr_info* info, size_t, void* data) {
            auto* wanted = static_cast<BuildIdSearch*>(data);
            const ElfW(Ehdr)* header = nullptr;
            for (int i = 0; i < info->dlpi_phnum; ++i) {
                if (info->dlpi_phdr[i].p_type == PT_LOAD && info->dlpi_phdr[i].p_offset == 0)
                    header = reinterpret_cast<const ElfW(Ehdr)*>(info->dlpi_addr + info->dlpi_phdr[i].p_vaddr);
            }
            if (header != wanted->base) return 0;
            for (int i = 0; i < info->dlpi_phnum; ++i) {
                const ElfW(Phdr)& note = info->dlpi_phdr[i];
                if (note.p_type != PT_NOTE) continue;
                const auto* at = reinterpret_cast<const uint8_t*>(info->dlpi_addr + note.p_vaddr);
                const uint8_t* end = at + note.p_memsz;
                while (at + sizeof(ElfW(Nhdr)) <= end) {
                    const auto* n = reinterpret_cast<const ElfW(Nhdr)*>(at);
                    const uint8_t* name = at + sizeof(ElfW(Nhdr));
                    const uint8_t* desc = name + ((n->n_namesz + 3) & ~3u);
                    if (desc + n->n_descsz > end) break;
                    if (n->n_type == NT_GNU_BUILD_ID && n->n_namesz == 4 && memcmp(name, "GNU", 4) == 0) {
                        char digits[3];
                        for (uint32_t b = 0; b < n->n_descsz; ++b) {
                            snprintf(digits, sizeof(digits), "%02x", desc[b]);
                            wanted->hex += digits;
                        }
                        return 1;
                    }
                    at = desc + ((n->n_descsz + 3) & ~3u);
                }
            }
            return 1;
        },
        &search);
    return search.hex.empty() ? "unknown" : search.hex;
}

// FIPS-197 appendix C.1 through launcher/crypto.h, both directions: logged before an install.
bool AesKnownAnswer() {
    static const uint8_t key[16] = {0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
                                    0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f};
    static const uint8_t plain[16] = {0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77,
                                      0x88, 0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff};
    static const uint8_t cipher[16] = {0x69, 0xc4, 0xe0, 0xd8, 0x6a, 0x7b, 0x04, 0x30,
                                       0xd8, 0xcd, 0xb7, 0x80, 0x70, 0xb4, 0xc5, 0x5a};
    dcp::crypto::AesKey aes;
    uint8_t block[16];
    memcpy(block, plain, sizeof(block));
    if (!aes.Init(dcp::crypto::AesMode::kEcb, key) || !aes.Encrypt(block, sizeof(block)) ||
        memcmp(block, cipher, sizeof(block)) != 0) {
        return false;
    }
    return aes.Decrypt(block, sizeof(block)) && memcmp(block, plain, sizeof(block)) == 0;
}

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
    dcp_log("native library: Dragon's Crown Pro PC %s (Android %s, experimental), build %s, pid %d",
            dcp::net::port_version().c_str(), kAbi, DCP_BUILD_FINGERPRINT, static_cast<int>(getpid()));
    static const std::string build_id = LibraryBuildId();
    dcp_log("native library: BuildId %s", build_id.c_str());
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
    std::string text = std::string("version: ") + dcp::net::port_version() + "\nbuild: " + DCP_BUILD_FINGERPRINT +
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
    JNIEnv* env, jclass, jstring request, jstring hook_dir, jstring health_dir, jstring blocked, jobjectArray bundled,
    jobjectArray legacy, jobjectArray custom, jobjectArray extra, jstring recommendation, jstring memory_mode) {
    // {directory, library, name, error, id, family, generations, minimum API, version, library SHA-256, page size,
    // models, memory modes, SYSMEM GPUs, experimental GPUs, automatic GPUs} (VulkanDriverStore.fields)
    static constexpr jsize kFields = 16;
    const auto fields = [env](jobjectArray array) {
        std::array<std::string, kFields> out;
        const jsize count = array ? std::min(env->GetArrayLength(array), kFields) : 0;
        for (jsize i = 0; i < count; ++i) {
            const auto item = static_cast<jstring>(env->GetObjectArrayElement(array, i));
            out[i] = String(env, item);
            env->DeleteLocalRef(item);
        }
        return out;
    };
    const auto package = [](const std::array<std::string, kFields>& f) {
        return dcp_driver_package{f[0].c_str(), f[1].c_str(), f[2].c_str(), f[3].c_str(),
                                  f[4].c_str(), f[5].c_str(), f[6].c_str(), std::atoi(f[7].c_str()),
                                  f[8].c_str(), f[9].c_str(), std::atol(f[10].c_str()), f[11].c_str(),
                                  f[12].c_str(), f[13].c_str(), f[14].c_str(), f[15].c_str()};
    };
    const auto ours = fields(bundled);
    const auto old = fields(legacy);
    const auto theirs = fields(custom);
    const auto chosen = fields(extra);
    const std::string request_text = String(env, request), hooks = String(env, hook_dir),
                      health = String(env, health_dir), failed = String(env, blocked),
                      recommended = String(env, recommendation), memory = String(env, memory_mode);
    const dcp_driver_selection selection{request_text.c_str(), hooks.c_str(), health.c_str(), failed.c_str(),
                                         package(ours), package(old), package(theirs), package(chosen),
                                         recommended.c_str(), memory.c_str()};
    char message[1024] = "";
    const int result = dcp_vulkan_driver_configure(&selection, message, sizeof(message));
    return Java(env, (std::string(result == 0 ? "" : "NOT APPLIED: ") + message).c_str());
}

JNIEXPORT jint JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativeAdrenoModel(JNIEnv* env, jclass,
                                                                                       jstring health_dir) {
    return dcp_vulkan_driver_adreno_model(String(env, health_dir).c_str());
}

JNIEXPORT jstring JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativeVulkanDriverIdentity(JNIEnv* env,
                                                                                                   jclass) {
    char identity[1024] = "";
    dcp_vulkan_driver_identity(identity, sizeof(identity));
    return Java(env, identity);
}

JNIEXPORT jstring JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativeVulkanDriverReport(JNIEnv* env, jclass) {
    char report[2048] = "";
    dcp_vulkan_driver_describe(report, sizeof(report));
    return Java(env, report);
}

JNIEXPORT jboolean JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativePadKey(JNIEnv*, jclass, jint device,
                                                                                      jint keycode, jboolean down) {
    return runtime_pad_android_key(device, keycode, down ? 1 : 0) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativePadAxes(JNIEnv*, jclass, jint device,
                                                                                   jfloat lx, jfloat ly, jfloat rx,
                                                                                   jfloat ry, jfloat l2, jfloat r2,
                                                                                   jfloat hat_x, jfloat hat_y) {
    runtime_pad_android_axes(device, lx, ly, rx, ry, l2, r2, hat_x, hat_y);
}

JNIEXPORT void JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativePadDevices(JNIEnv* env, jclass,
                                                                                      jintArray ids,
                                                                                      jlongArray identities,
                                                                                      jintArray numbers) {
    enum { kMax = 16 };
    jint id[kMax] = {}, number[kMax] = {};
    jlong identity[kMax] = {};
    jsize count = ids ? env->GetArrayLength(ids) : 0;
    if (!identities || !numbers || env->GetArrayLength(identities) < count || env->GetArrayLength(numbers) < count)
        count = 0;
    if (count > kMax) count = kMax;
    if (count) {
        env->GetIntArrayRegion(ids, 0, count, id);
        env->GetLongArrayRegion(identities, 0, count, identity);
        env->GetIntArrayRegion(numbers, 0, count, number);
    }
    int32_t device_ids[kMax], device_numbers[kMax];
    uint64_t device_identities[kMax];
    for (jsize i = 0; i < count; ++i) {
        device_ids[i] = id[i];
        device_numbers[i] = number[i];
        device_identities[i] = static_cast<uint64_t>(identity[i]);
    }
    runtime_pad_android_devices(device_ids, device_identities, device_numbers, static_cast<size_t>(count));
}

JNIEXPORT jint JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativePadRumble(JNIEnv*, jclass, jint player) {
    return runtime_pad_android_rumble(player);
}

JNIEXPORT jint JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativePadDevice(JNIEnv*, jclass, jint player) {
    return runtime_pad_android_device(player);
}

JNIEXPORT void JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativePadVirtual(JNIEnv*, jclass, jint buttons,
                                                                                      jint touchpad, jint lx, jint ly,
                                                                                      jint rx, jint ry, jint l2,
                                                                                      jint r2) {
    runtime_pad_android_virtual(static_cast<uint32_t>(buttons), touchpad, lx, ly, rx, ry, l2, r2);
}

JNIEXPORT void JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativePadVirtualEnabled(JNIEnv*, jclass,
                                                                                             jboolean enabled) {
    runtime_pad_android_virtual_enabled(enabled ? 1 : 0);
}

JNIEXPORT void JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativePadDirectTouch(JNIEnv*, jclass,
                                                                                         jboolean enabled) {
    runtime_pad_android_direct_touch(enabled ? 1 : 0);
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

static bool OnShownRows(jfloat y) {
#ifdef DCP_ANDROID_GPU
    const DcpUltrawide::Rows rows = DcpUltrawide::PresentedRows();
    return dcp_touch_on_rows(GameTouchArea(), y, rows.top, rows.bottom) != 0;
#else
    (void)y;
    return true;
#endif
}

static bool OverlayCapturesInput() {
#ifdef DCP_ANDROID_GPU
    return dcpgpu_overlay_captures_input() != 0;
#else
    return false;
#endif
}

// The fingers that went down while a port menu held the input: they stay the menu's until they lift.
static std::atomic<uint64_t> g_ui_fingers{0};

static bool RouteToMenu(jint action, jint finger, jfloat x, jfloat y) {
    if (finger < 0 || finger >= 64) return false;
    const uint64_t bit = uint64_t(1) << finger;
    if (action == 0 && OverlayCapturesInput()) g_ui_fingers.fetch_or(bit);
    if ((g_ui_fingers.load() & bit) == 0) return false;
    dcp_game_ui_finger(action, finger, x, y);
    if (action >= 2) g_ui_fingers.fetch_and(~bit);
    return true;
}

// Actions are NativeBridge.TOUCH_*.
JNIEXPORT void JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativePadTouch(JNIEnv*, jclass, jint action,
                                                                                    jint finger, jfloat x, jfloat y,
                                                                                    jlong time_ns) {
    DcpTouchscreen* const screen = dcp_touchscreen_global();
    const uint64_t id = static_cast<uint64_t>(finger);
    const uint64_t time = static_cast<uint64_t>(time_ns);
    if (action >= 0 && action <= 3 && RouteToMenu(action, finger, x, y)) return;
    if (action > 3) {
        const uint64_t menu = g_ui_fingers.exchange(0);
        for (int f = 0; f < 64; ++f)
            if (menu & (uint64_t(1) << f)) dcp_game_ui_finger(3, f, 0.0f, 0.0f);
    }
    switch (action) {
    case 0:
        if (OnShownRows(y)) dcp_touchscreen_down(screen, id, GameTouchArea(), x, y, time);
        break;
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
    dcp_log("game boot: begin (%s), native build %s", guest_cpu_backend_name(), DCP_BUILD_FINGERPRINT);
    const int written = std::snprintf(report.data(), report.size(), "native build: %s\n", DCP_BUILD_FINGERPRINT);
    const size_t prefix = written > 0 && static_cast<size_t>(written) < report.size() ? static_cast<size_t>(written) : 0;
    const std::string game = String(env, game_dir);
#ifdef DCP_ANDROID_GPU
    const dcp::GameLock running(game + "/user/.game-running");
    if (!running.held()) dcp_log("game boot: the running-game lock was not taken");
#endif
    const int result = dcp_game_boot(game.c_str(), report.data() + prefix, report.size() - prefix);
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

JNIEXPORT void JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativeGameSafeArea(JNIEnv*, jclass, jint left,
                                                                                         jint top, jint right,
                                                                                         jint bottom, jint width,
                                                                                         jint height) {
#ifdef DCP_ANDROID_GPU
    dcp_game_set_safe_area(left, top, right, bottom, width, height);
#else
    (void)left, (void)top, (void)right, (void)bottom, (void)width, (void)height;
#endif
}

JNIEXPORT void JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativeGameBackground(JNIEnv*, jclass,
                                                                                          jboolean background) {
#ifdef DCP_ANDROID_GPU
    dcp_game_set_background(background ? 1 : 0);
#else
    (void)background;
#endif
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

// The run summary's sample of the game screen: render width, render height, Online Play (1 or 0), the last measured
// PSS in KiB, then the frame-time buckets; null before the video core runs.
JNIEXPORT jlongArray JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativeGameSnapshot(JNIEnv* env, jclass) {
#ifdef DCP_ANDROID_GPU
    if (dcp_game_gpu_active()) {
        uint64_t buckets[32] = {};
        const size_t count = dcpgpu_frame_times(buckets, sizeof(buckets) / sizeof(buckets[0]));
        int width = 0, height = 0;
        dcpgpu_render_size(&width, &height);
        std::vector<jlong> values = {width, height, runtime_online_play_enabled() ? 1 : 0,
                                     static_cast<jlong>(dcp_game_last_pss_kib())};
        for (size_t i = 0; i < count; ++i) values.push_back(static_cast<jlong>(buckets[i]));
        jlongArray out = env->NewLongArray(static_cast<jsize>(values.size()));
        if (out) env->SetLongArrayRegion(out, 0, static_cast<jsize>(values.size()), values.data());
        return out;
    }
#else
    (void)env;
#endif
    return nullptr;
}

// The installed build's title ID and label ("" when none is installed), for the run's log and report.
JNIEXPORT jstring JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativeActiveGame(JNIEnv* env, jclass,
                                                                                         jstring game_dir) {
    DcpActiveGame active{};
    if (dcp_game_active_info(String(env, game_dir).c_str(), &active) != 0) return Java(env, "");
    return Java(env, std::string(active.title_id) + "\n" + active.build_label);
}

JNIEXPORT jstring JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativeGameStorageRoot(JNIEnv* env, jclass,
                                                                                              jstring game_dir) {
    namespace storage = dcp::android::storage;
    const storage::Location location = storage::Resolve(std::filesystem::path(String(env, game_dir)));
    return Java(env, location.available() ? location.record.root.string() : std::string());
}

JNIEXPORT void JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativeCancelGameBoot(JNIEnv*, jclass) {
    dcp_log("game boot: cancel requested");
    dcp_game_boot_cancel();
}

JNIEXPORT jboolean JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativeGameSaveBusy(JNIEnv*, jclass) {
    return dcp_game_save_busy() ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativeGameExitRequested(JNIEnv*, jclass) {
    return dcp_game_exit_requested() ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativeGameMenuOpen(JNIEnv*, jclass) {
    return OverlayCapturesInput() ? JNI_TRUE : JNI_FALSE;
}

// NativeBridge.UI_KEY_*: the Options menu, or Back (Escape) for an open port menu or list.
JNIEXPORT void JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativeGameMenuKey(JNIEnv*, jclass, jint key) {
    dcp_game_ui_key(key);
}

JNIEXPORT jboolean JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativeCommsWheelAvailable(JNIEnv*, jclass) {
#ifdef DCP_ANDROID_GPU
    return comms_session_available() ? JNI_TRUE : JNI_FALSE;
#else
    return JNI_FALSE;
#endif
}

// The game's text dialog for the Android keyboard: {prompt, text} once, or null.
JNIEXPORT jobjectArray JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativeTextInputRequest(JNIEnv* env, jclass) {
    std::vector<char> prompt(512), text(1024);
    if (!dcp_game_text_request(prompt.data(), prompt.size(), text.data(), text.size())) return nullptr;
    jclass string_class = env->FindClass("java/lang/String");
    jobjectArray result = string_class ? env->NewObjectArray(2, string_class, nullptr) : nullptr;
    if (!result) return nullptr;
    env->SetObjectArrayElement(result, 0, Java(env, prompt.data()));
    env->SetObjectArrayElement(result, 1, Java(env, text.data()));
    return result;
}

JNIEXPORT void JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativeTextInputFinish(JNIEnv* env, jclass,
                                                                                          jstring text,
                                                                                          jboolean accepted) {
    dcp_game_text_finish(text ? String(env, text).c_str() : nullptr, accepted ? 1 : 0);
}

JNIEXPORT void JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativeAudioForeground(JNIEnv*, jclass,
                                                                                          jboolean foreground) {
    dcp_aaudio_set_foreground(foreground ? 1 : 0);
}

JNIEXPORT void JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativeAudioFocus(JNIEnv*, jclass, jboolean focus) {
    dcp_aaudio_set_focus(focus ? 1 : 0);
}

JNIEXPORT jobjectArray JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativeInstallGame(
    JNIEnv* env, jclass, jint fd, jstring name, jstring source, jstring game_dir, jboolean prepared, jboolean reinstall,
    jobject listener) {
    dcp::android::InstallRequest request;
    request.fd = fd;
    request.name = String(env, name);
    request.source = String(env, source);
    request.game_dir = String(env, game_dir);
    request.prepared = prepared == JNI_TRUE;
    request.reinstall = reinstall == JNI_TRUE;
    request.heartbeat_seconds = 10;
    const bool aes_ok = AesKnownAnswer();
    request.environment = std::string("build ") + DCP_BUILD_FINGERPRINT + "; crypto " + OPENSSL_VERSION_TEXT +
                          (aes_ok ? "" : " (AES known answer FAILED)");
    dcp_log("install: begin (%s); crypto %s, AES known answer %s", fd >= 0 ? "package document" : "folder copy",
            OPENSSL_VERSION_TEXT, aes_ok ? "ok" : "FAILED");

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

// Not cleared by nativeInstallGame itself: a cancel between Java's check and that call would be lost.
JNIEXPORT void JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativeBeginInstall(JNIEnv*, jclass) {
    g_install_cancel = false;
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
