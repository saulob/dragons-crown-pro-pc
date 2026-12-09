// SPDX-License-Identifier: GPL-2.0-or-later
// The desktop launcher (launcher/launcher.cpp, every page) on Android: dcp::LauncherHost over EGL and OpenGL ES 3 on
// LauncherActivity's surface. One finger is the pointer (dcp_touch_pointer.h) and the system keyboard types into the
// focused field. The launcher runs on its own thread; the activity's thread only queues input and hands over surfaces.
#include "host.h"

#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <android/native_window_jni.h>
#include <jni.h>
#include <pthread.h>
#include <time.h>

#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

#include <SDL3/SDL.h>
#include <imgui.h>

#include "dcp_android_log.h"
#include "dcp_launcher.h"
#include "dcp_touch_pointer.h"
#include "game_import.h"
#include "game_process.h"
#include "imgui_impl_opengl3.h"

// launcher.cpp maps SDL key events for the Controls page's keyboard rows, which Android does not show.
ImGuiKey ImGui_ImplSDL3_KeyEventToImGuiKey(SDL_Keycode, SDL_Scancode) {
    return ImGuiKey_None;
}

namespace {

constexpr float kDesignWidth = 1280.0f; // the desktop launcher's default window, scaled up to fill the screen
constexpr float kDesignHeight = 720.0f;

struct Input {
    enum Type { kFinger, kText, kKey, kBack, kFocus };
    explicit Input(Type kind) : type(kind) {}
    Type type;
    DcpTouchPointer::Phase phase = DcpTouchPointer::Phase::kDown;
    int64_t finger = 0;
    float x = 0.0f, y = 0.0f;
    std::string text;
    ImGuiKey key = ImGuiKey_None;
    bool focused = true;
};

struct Shared {
    std::mutex lock;
    std::condition_variable changed;
    ANativeWindow* pending = nullptr; // the activity's surface, taken by the launcher thread
    bool window_changed = false;
    bool window_taken = true;
    bool running = false;
    bool quit = false;
    bool wants_text = false;
    std::deque<Input> input;
};
Shared g;

struct Gl {
    EGLDisplay display = EGL_NO_DISPLAY;
    EGLConfig config = nullptr;
    EGLContext context = EGL_NO_CONTEXT;
    EGLSurface idle = EGL_NO_SURFACE; // 1x1, current while there is no window
    EGLSurface surface = EGL_NO_SURFACE;
    ANativeWindow* window = nullptr;
    int width = 0, height = 0;
    std::vector<GLuint> textures;
    DcpTouchPointer::Finger finger;
    double last_frame = 0.0;
};
Gl gl;

double Seconds() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

float Scale() {
    if (gl.width <= 0 || gl.height <= 0) return 1.0f;
    const float scale = std::min(gl.width / kDesignWidth, gl.height / kDesignHeight);
    return scale < 1.0f ? 1.0f : scale;
}

void DropSurface() {
    if (gl.surface != EGL_NO_SURFACE) {
        eglMakeCurrent(gl.display, gl.idle, gl.idle, gl.context);
        eglDestroySurface(gl.display, gl.surface);
        gl.surface = EGL_NO_SURFACE;
    }
    if (gl.window) {
        ANativeWindow_release(gl.window);
        gl.window = nullptr;
    }
    gl.width = gl.height = 0;
}

// Launcher thread: takes the surface the activity last handed over. The activity waits for this before its
// surfaceDestroyed returns, since the window must not be drawn to afterwards.
void TakeWindow() {
    std::unique_lock lock(g.lock);
    if (!g.window_changed) return;
    DropSurface();
    gl.window = g.pending;
    g.pending = nullptr;
    g.window_changed = false;
    g.window_taken = true;
    lock.unlock();
    g.changed.notify_all();
    if (!gl.window) return;
    gl.surface = eglCreateWindowSurface(gl.display, gl.config, gl.window, nullptr);
    if (gl.surface == EGL_NO_SURFACE || !eglMakeCurrent(gl.display, gl.surface, gl.surface, gl.context)) {
        dcp_log("launcher: no EGL window surface (error %#x)", eglGetError());
        DropSurface();
        return;
    }
    eglSwapInterval(gl.display, 1);
    eglQuerySurface(gl.display, gl.surface, EGL_WIDTH, &gl.width);
    eglQuerySurface(gl.display, gl.surface, EGL_HEIGHT, &gl.height);
    dcp_log("launcher: surface %dx%d, scale %.2f", gl.width, gl.height, Scale());
}

bool OpenGl(std::string& failure) {
    gl.display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (gl.display == EGL_NO_DISPLAY || !eglInitialize(gl.display, nullptr, nullptr)) {
        failure = "EGL is not available.";
        return false;
    }
    const EGLint config_attributes[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_SURFACE_TYPE,
                                        EGL_WINDOW_BIT | EGL_PBUFFER_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8,
                                        EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE};
    EGLint count = 0;
    if (!eglChooseConfig(gl.display, config_attributes, &gl.config, 1, &count) || count < 1) {
        failure = "No OpenGL ES 3 configuration for the launcher.";
        return false;
    }
    const EGLint context_attributes[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    gl.context = eglCreateContext(gl.display, gl.config, EGL_NO_CONTEXT, context_attributes);
    const EGLint idle_attributes[] = {EGL_WIDTH, 1, EGL_HEIGHT, 1, EGL_NONE};
    gl.idle = gl.context != EGL_NO_CONTEXT ? eglCreatePbufferSurface(gl.display, gl.config, idle_attributes)
                                           : EGL_NO_SURFACE;
    if (gl.idle == EGL_NO_SURFACE || !eglMakeCurrent(gl.display, gl.idle, gl.idle, gl.context)) {
        failure = "The launcher could not create its OpenGL ES 3 context.";
        return false;
    }
    return true;
}

void CloseGl() {
    if (gl.display == EGL_NO_DISPLAY) return;
    DropSurface();
    eglMakeCurrent(gl.display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    if (gl.idle != EGL_NO_SURFACE) eglDestroySurface(gl.display, gl.idle);
    if (gl.context != EGL_NO_CONTEXT) eglDestroyContext(gl.display, gl.context);
    eglTerminate(gl.display);
    gl = Gl{};
}

void Feed(const Input& in) {
    ImGuiIO& io = ImGui::GetIO();
    switch (in.type) {
    case Input::kFinger:
        if (in.phase == DcpTouchPointer::Phase::kDown ? gl.finger.down : !DcpTouchPointer::Owns(gl.finger, in.finger))
            return;
        DcpTouchPointer::Handle(gl.finger, io, in.phase, in.finger, in.x, in.y, 1.0f / 18.0f);
        return;
    case Input::kText: io.AddInputCharactersUTF8(in.text.c_str()); return;
    case Input::kKey:
        io.AddKeyEvent(in.key, true);
        io.AddKeyEvent(in.key, false);
        return;
    case Input::kBack:
        io.AddKeyEvent(ImGuiKey_Escape, true);
        io.AddKeyEvent(ImGuiKey_Escape, false);
        return;
    case Input::kFocus: io.AddFocusEvent(in.focused); return;
    }
}

void Queue(Input in) {
    {
        std::scoped_lock lock(g.lock);
        if (!g.running) return;
        g.input.push_back(std::move(in));
    }
    g.changed.notify_all();
}

} // namespace

namespace dcp {

void ShowNativeError(const std::string& title, const std::string& text) {
    dcp_log("launcher: %s: %s", title.c_str(), text.c_str());
}

bool LauncherHost::Open(const HostOptions& options) {
    hidden_ = options.hidden;
    if (!OpenGl(failure_text_)) {
        CloseGl();
        return false;
    }
    imgui_ = ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
    io.BackendFlags |= ImGuiBackendFlags_HasGamepad;
    if (!ImGui_ImplOpenGL3_Init("#version 300 es")) {
        failure_text_ = "The launcher's OpenGL ES 3 renderer did not start.";
        Close();
        return false;
    }
    TakeWindow();
    return true;
}

void LauncherHost::Show() {}

void LauncherHost::Close() {
    if (imgui_) {
        for (GLuint texture : gl.textures) glDeleteTextures(1, &texture);
        gl.textures.clear();
        ImGui_ImplOpenGL3_Shutdown();
        ImGui::DestroyContext(imgui_);
        imgui_ = nullptr;
    }
    CloseGl();
}

bool LauncherHost::WaitForFrame() {
    for (;;) {
        TakeWindow();
        std::deque<Input> input;
        {
            std::unique_lock lock(g.lock);
            if (g.quit) return false;
            if (gl.surface == EGL_NO_SURFACE && !g.window_changed) {
                g.changed.wait_for(lock, std::chrono::milliseconds(250));
                continue;
            }
            input.swap(g.input);
        }
        for (const Input& in : input) Feed(in);
        if (gl.surface != EGL_NO_SURFACE) break;
    }
    const FrameWait wait = pacer_.Next(static_cast<int64_t>(Seconds() * 1e9));
    if (wait.wait_ns > 0) {
        const timespec pause{static_cast<time_t>(wait.wait_ns / 1000000000), static_cast<long>(wait.wait_ns % 1000000000)};
        nanosleep(&pause, nullptr);
    }
    return true;
}

void LauncherHost::BeginFrame() {
    ImGuiIO& io = ImGui::GetIO();
    const float scale = Scale();
    io.DisplaySize = ImVec2(gl.width / scale, gl.height / scale);
    io.DisplayFramebufferScale = ImVec2(scale, scale);
    const double now = Seconds();
    io.DeltaTime = gl.last_frame > 0.0 && now > gl.last_frame ? static_cast<float>(now - gl.last_frame) : 1.0f / 60.0f;
    gl.last_frame = now;
    ImGui_ImplOpenGL3_NewFrame();
    ImGui::NewFrame();
}

void LauncherHost::EndFrame(const ImVec4& clear, const char*) {
    ImGui::Render();
    {
        std::scoped_lock lock(g.lock);
        g.wants_text = ImGui::GetIO().WantTextInput;
    }
    glViewport(0, 0, gl.width, gl.height);
    glClearColor(clear.x, clear.y, clear.z, clear.w);
    glClear(GL_COLOR_BUFFER_BIT);
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
    if (!eglSwapBuffers(gl.display, gl.surface)) {
        dcp_log("launcher: present failed (error %#x); waiting for a new surface", eglGetError());
        DropSurface();
    }
}

bool LauncherHost::Fullscreen() const { return true; }

void LauncherHost::SetFullscreen(bool) {}

std::optional<WindowState> LauncherHost::State() const { return std::nullopt; }

ImTextureID LauncherHost::CreateTexture(const uint8_t* rgba, int width, int height) {
    if (!rgba || width <= 0 || height <= 0) return ImTextureID{};
    GLuint texture = 0;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    gl.textures.push_back(texture);
    return static_cast<ImTextureID>(texture);
}

void LauncherHost::DestroyTexture(ImTextureID texture) {
    const GLuint id = static_cast<GLuint>(texture);
    for (auto it = gl.textures.begin(); it != gl.textures.end(); ++it) {
        if (*it == id) {
            glDeleteTextures(1, &id);
            gl.textures.erase(it);
            return;
        }
    }
}

} // namespace dcp

extern "C" {

// The launcher for the installed game in `game_dir`; blocks until Play (1), Quit (0) or an error (-1).
JNIEXPORT jint JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativeLauncherRun(JNIEnv* env, jclass,
                                                                                       jstring game_dir,
                                                                                       jstring base_dir) {
    const char* game = env->GetStringUTFChars(game_dir, nullptr);
    const char* base = env->GetStringUTFChars(base_dir, nullptr);
    std::string game_path = game ? game : "", base_path = base ? base : "";
    if (game) env->ReleaseStringUTFChars(game_dir, game);
    if (base) env->ReleaseStringUTFChars(base_dir, base);
    setenv("DCP_ANDROID_BASE_PATH", (base_path + "/").c_str(), 1);
    setenv(dcp::kGameLockVariable, (game_path + "/user/.game-running").c_str(), 1);

    DcpActiveGame active{};
    const bool installed = dcp_game_active_info(game_path.c_str(), &active) == 0;
    const std::string user_dir = game_path + "/user";
    const std::string settings = user_dir + "/dcp.ini";
    const std::string logs = game_path + "/../logs";
    // Without a prepared build the paths only name the roots (game_import.h) the Play page installs into.
    const std::string app0 = installed ? active.app0 : game_path + "/" DCP_GAME_PREPARED_DIR "/none";
    const std::string image_dir = installed ? active.image_dir : game_path + "/" DCP_GAME_IMAGE_DIR "/none";
    DcpLauncherConfig config{};
    config.app0 = app0.c_str();
    config.image_dir = image_dir.c_str();
    config.user_dir = user_dir.c_str();
    config.settings_file = settings.c_str();
    config.logs_dir = logs.c_str();
    config.force_show = 1;
    {
        std::scoped_lock lock(g.lock);
        g.running = true;
        g.quit = false;
        g.input.clear();
    }
    dcp_log("launcher: opening for %s (%s)", game_path.c_str(), installed ? active.build_label : "no game installed");
    const DcpLauncherResult result = dcp_launcher_run(&config);
    {
        std::scoped_lock lock(g.lock);
        g.running = false;
        g.input.clear();
    }
    g.changed.notify_all();
    dcp_log("launcher: closed (%d)", static_cast<int>(result));
    return result == DCP_LAUNCHER_PLAY || result == DCP_LAUNCHER_GAME_STARTED ? 1 : result == DCP_LAUNCHER_QUIT ? 0 : -1;
}

// The activity's surface, or null when it is destroyed; false when the launcher did not let go of it in time.
JNIEXPORT jboolean JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativeLauncherSurface(JNIEnv* env, jclass,
                                                                                           jobject surface) {
    ANativeWindow* window = surface ? ANativeWindow_fromSurface(env, surface) : nullptr;
    std::unique_lock lock(g.lock);
    if (g.pending) ANativeWindow_release(g.pending);
    g.pending = window;
    g.window_changed = true;
    g.window_taken = false;
    g.changed.notify_all();
    if (!g.running) return JNI_TRUE;
    return g.changed.wait_for(lock, std::chrono::seconds(2), [] { return g.window_taken || !g.running; }) ? JNI_TRUE
                                                                                                         : JNI_FALSE;
}

// action: 0 down, 1 move, 2 up, 3 cancel; x and y in 0..1 of the surface.
JNIEXPORT void JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativeLauncherTouch(JNIEnv*, jclass, jint action,
                                                                                         jint finger, jfloat x,
                                                                                         jfloat y) {
    if (action < 0 || action > 3) return;
    Input in{Input::kFinger};
    in.phase = static_cast<DcpTouchPointer::Phase>(action);
    in.finger = finger;
    in.x = x;
    in.y = y;
    Queue(std::move(in));
}

JNIEXPORT void JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativeLauncherText(JNIEnv* env, jclass,
                                                                                        jstring text) {
    const char* utf8 = text ? env->GetStringUTFChars(text, nullptr) : nullptr;
    if (!utf8) return;
    Input in{Input::kText};
    in.text = utf8;
    env->ReleaseStringUTFChars(text, utf8);
    Queue(std::move(in));
}

// The system keyboard's editing keys (0 Backspace, 1 Enter, 2 Delete, 3 Left, 4 Right, 5 Tab) and a gamepad's
// navigation (6 to 9 D-pad up, down, left, right; 10 activate; 11 cancel; 12 L1; 13 R1), as NativeBridge numbers them.
JNIEXPORT void JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativeLauncherKey(JNIEnv*, jclass, jint key) {
    static constexpr ImGuiKey kKeys[] = {
        ImGuiKey_Backspace,        ImGuiKey_Enter,           ImGuiKey_Delete,          ImGuiKey_LeftArrow,
        ImGuiKey_RightArrow,       ImGuiKey_Tab,             ImGuiKey_GamepadDpadUp,   ImGuiKey_GamepadDpadDown,
        ImGuiKey_GamepadDpadLeft,  ImGuiKey_GamepadDpadRight, ImGuiKey_GamepadFaceDown, ImGuiKey_GamepadFaceRight,
        ImGuiKey_GamepadL1,        ImGuiKey_GamepadR1};
    if (key < 0 || key >= static_cast<jint>(sizeof(kKeys) / sizeof(*kKeys))) return;
    Input in{Input::kKey};
    in.key = kKeys[key];
    Queue(std::move(in));
}

JNIEXPORT void JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativeLauncherBack(JNIEnv*, jclass) {
    Queue(Input{Input::kBack});
}

JNIEXPORT void JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativeLauncherFocus(JNIEnv*, jclass,
                                                                                         jboolean focused) {
    Input in{Input::kFocus};
    in.focused = focused;
    Queue(std::move(in));
}

// Ends a running launcher as its Quit button does.
JNIEXPORT void JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativeLauncherQuit(JNIEnv*, jclass) {
    {
        std::scoped_lock lock(g.lock);
        g.quit = true;
    }
    g.changed.notify_all();
}

// True while a text field of the launcher has the focus: the activity shows the system keyboard.
JNIEXPORT jboolean JNICALL Java_io_github_dragonscrownpropc_NativeBridge_nativeLauncherWantsText(JNIEnv*, jclass) {
    std::scoped_lock lock(g.lock);
    return g.running && g.wants_text ? JNI_TRUE : JNI_FALSE;
}

} // extern "C"
