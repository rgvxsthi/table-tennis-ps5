/**
 * host_window.cpp — the screen of the PlayStation 5, with the EGL of ps5-opengl
 * Rockstar Presents Table Tennis
 *
 * Not part of the original game.
 */
#include "platform/platform.h"

#if TT_PLATFORM_PS5

#include "platform/host_window.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <mutex>
#include <string>
#include <utility>

#include <sys/stat.h>

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <ps5_opengl_display_modes.h>

#include "platform/host_ball_test.hpp"
#include "platform/host_files.h"
#include "platform/host_sound_test.hpp"
#include "platform/opengl/gl_objects.hpp"

/** For malloc, in bytes. native-app/app_heap.c of ps5-opengl asks for it; OpenGL uses most of it. */
extern "C" const size_t ps5_opengl_heap_size = 0x40000000;

/**
 * In place of the library's own function, see tools/ps5/build.sh. It measures each drawing call with six of these, and the
 * console needs almost 1 microsecond to tell the time. The counter of the processor is compared with the clock once.
 */
extern "C" int64_t __wrap_os_time_get_nano() {
    constexpr int64_t kMeasured = 100000000;    // nanoseconds
    static const auto readClock = [] {
        timespec now;
        clock_gettime(CLOCK_MONOTONIC, &now);
        return static_cast<int64_t>(now.tv_sec) * 1000000000 + now.tv_nsec;
    };
    static const int64_t s_firstTime = readClock();
    static const uint64_t s_firstCount = __builtin_ia32_rdtsc();
    static std::atomic<double> s_length{0.0};   // of a count, in nanoseconds
    double length = s_length.load(std::memory_order_relaxed);
    if (length == 0.0) {
        const int64_t time = readClock();
        if (time - s_firstTime < kMeasured) {
            return time;
        }
        length = static_cast<double>(time - s_firstTime) / static_cast<double>(__builtin_ia32_rdtsc() - s_firstCount);
        s_length = length;
    }
    return s_firstTime + static_cast<int64_t>(static_cast<double>(__builtin_ia32_rdtsc() - s_firstCount) * length);
}

namespace {

EGLDisplay s_display = EGL_NO_DISPLAY;
EGLSurface s_surface = EGL_NO_SURFACE;
EGLContext s_context = EGL_NO_CONTEXT;
std::once_flag s_wasInited;

/** The context is left to the thread that draws. */
void Init() {
    static const EGLint kConfig[] = {
        EGL_SURFACE_TYPE, EGL_WINDOW_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT,
        EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE,
    };
    static const EGLint kContext[] = {
        EGL_CONTEXT_MAJOR_VERSION_KHR, 4, EGL_CONTEXT_MINOR_VERSION_KHR, 5,
        EGL_CONTEXT_OPENGL_PROFILE_MASK_KHR, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT_KHR, EGL_NONE,
    };
    // The library keeps the shaders that it has compiled there; without it the first match of each start stutters.
    const std::string shaders = std::string(hostFiles_GetCacheFolder()) + "/shaders";
    mkdir(hostFiles_GetCacheFolder(), 0777);
    mkdir(shaders.c_str(), 0777);
    setenv("PS5_SHADER_CACHE_DIR", shaders.c_str(), 1);
    // The library then does its work in a thread of its own. That is most of the time of a picture.
    setenv("PS5_GLTHREAD", "1", 1);
    // The log is a file. hostWindow_Update writes it once a second, so that no message holds up a picture.
    setvbuf(stdout, nullptr, _IOFBF, 1 << 20);
    setvbuf(stderr, nullptr, _IOFBF, 1 << 20);
    EGLConfig config = nullptr;
    EGLint count = 0;
    s_display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    // The console makes it smaller for a screen with fewer lines. Without this it would be 1920x1080.
    if (!eglSetDisplayModePS5(s_display, 3840, 2160) || !eglSetDisplayRefreshPS5(s_display, 60)) {
        std::fprintf(stderr, "[opengl] the screen does not get 2160 lines: %x\n", static_cast<unsigned>(eglGetError()));
    }
    if (s_display == EGL_NO_DISPLAY || !eglInitialize(s_display, nullptr, nullptr) || !eglBindAPI(EGL_OPENGL_API) ||
        !eglChooseConfig(s_display, kConfig, &config, 1, &count) || count != 1) {
        std::fprintf(stderr, "[opengl] there is no display: %x\n", static_cast<unsigned>(eglGetError()));
        return;
    }
    s_surface = eglCreateWindowSurface(s_display, config, static_cast<EGLNativeWindowType>(0), nullptr);
    s_context = eglCreateContext(s_display, config, EGL_NO_CONTEXT, kContext);
    if (s_surface == EGL_NO_SURFACE || s_context == EGL_NO_CONTEXT) {
        std::fprintf(stderr, "[opengl] there is no context: %x\n", static_cast<unsigned>(eglGetError()));
    }
}

}  // namespace

bool opengl::MakeCurrent() {
    std::call_once(s_wasInited, Init);
    if (s_context == EGL_NO_CONTEXT || !eglBindAPI(EGL_OPENGL_API) ||
        !eglMakeCurrent(s_display, s_surface, s_surface, s_context)) {
        return false;
    }
    static std::once_flag s_hasInterval;
    // With 1 the library waits for the graphics chip before it shows a picture, and the chip then waits for the next one.
    // With 0 a picture is also only shown when the screen begins a new one, and the one after the next waits for that.
    std::call_once(s_hasInterval, [] { eglSwapInterval(s_display, 0); });
    return true;
}

void opengl::ReleaseCurrent() {
    eglMakeCurrent(s_display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
}

void opengl::GetWindowSize(int& width, int& height) {
    eglQuerySurface(s_display, s_surface, EGL_WIDTH, &width);
    eglQuerySurface(s_display, s_surface, EGL_HEIGHT, &height);
}

void opengl::SwapWindow() {
    static bool s_wasReported = false;
    if (!eglSwapBuffers(s_display, s_surface) && !std::exchange(s_wasReported, true)) {
        std::fprintf(stderr, "[opengl] a picture cannot be shown: %x\n", static_cast<unsigned>(eglGetError()));
    }
}

double opengl::GetRefreshRate() {
    return 60.0;
}

void hostWindow_Update() {
    static time_t s_lastWrite = 0;
    if (const time_t now = time(nullptr); now != std::exchange(s_lastWrite, now)) {
        std::fflush(stdout);
        std::fflush(stderr);
    }
    hostBallTest_Update();
    hostSoundTest_Update();
    std::call_once(s_wasInited, Init);
}

/** Any thread. The log tells of the frames 1, 10, 100 and so on. */
void hostWindow_FinishFrame() {
    static uint32_t s_frameCount = 0;
    static uint32_t s_nextReport = 1;
    if (++s_frameCount == s_nextReport) {
        timespec now;
        clock_gettime(CLOCK_MONOTONIC, &now);
        std::fprintf(stderr, "[host] frame %u finished at %lld.%03ld s\n", s_frameCount, static_cast<long long>(now.tv_sec),
                     now.tv_nsec / 1000000);
        s_nextReport *= 10;
    }
}

/** The renderer clears the picture itself. */
void hostWindow_Clear() {}

#endif
