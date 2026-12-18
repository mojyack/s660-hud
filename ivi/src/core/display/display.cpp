#include <array>

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <coop/promise.hpp>

#include "../log.hpp"
#include "display.hpp"

auto Display::init_egl(const EGLenum platform, void* const native_display, void* const native_window, const EGLint visual_id) -> bool {
    egl_display = eglGetPlatformDisplay(platform, native_display, nullptr);
    ensure(egl_display != EGL_NO_DISPLAY, "eglGetPlatformDisplay(0x{:x})", platform);
    ensure(eglInitialize(egl_display, nullptr, nullptr), "eglInitialize: 0x{:x}", eglGetError());
    ensure(eglBindAPI(EGL_OPENGL_ES_API));

    const EGLint config_attrs[] = {
        EGL_SURFACE_TYPE, native_window != nullptr ? EGL_WINDOW_BIT : EGL_DONT_CARE,
        EGL_RED_SIZE, 8,
        EGL_GREEN_SIZE, 8,
        EGL_BLUE_SIZE, 8,
        EGL_DEPTH_SIZE, 16, // the map orders its layers by depth (nav/map/renderer.cpp)
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
        EGL_NONE};
    auto configs = std::array<EGLConfig, 64>();
    auto count   = EGLint(0);
    ensure(eglChooseConfig(egl_display, config_attrs, configs.data(), configs.size(), &count) && count > 0, "no EGL config");
    auto config = configs[0];
    if(visual_id != 0) {
        // GBM: the config must match the scanout buffer format
        auto found = false;
        for(auto i = 0; i < count && !found; i += 1) {
            auto id = EGLint(0);
            if(eglGetConfigAttrib(egl_display, configs[i], EGL_NATIVE_VISUAL_ID, &id) && id == visual_id) {
                config = configs[i];
                found  = true;
            }
        }
        ensure(found, "no EGL config for visual 0x{:x}", visual_id);
    }

    const EGLint context_attrs[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
    egl_context                  = eglCreateContext(egl_display, config, EGL_NO_CONTEXT, context_attrs);
    ensure(egl_context != EGL_NO_CONTEXT, "eglCreateContext: 0x{:x}", eglGetError());
    if(native_window != nullptr) {
        egl_surface = eglCreatePlatformWindowSurface(egl_display, config, native_window, nullptr);
        ensure(egl_surface != EGL_NO_SURFACE, "eglCreatePlatformWindowSurface: 0x{:x}", eglGetError());
    }
    ensure(eglMakeCurrent(egl_display, egl_surface, egl_surface, egl_context), "eglMakeCurrent: 0x{:x}", eglGetError());
    LOG_INFO(logger, "gl: {} / {}", reinterpret_cast<const char*>(glGetString(GL_RENDERER)), reinterpret_cast<const char*>(glGetString(GL_VERSION)));
    return true;
}

auto Display::deinit_egl() -> void {
    if(egl_display == EGL_NO_DISPLAY) {
        return;
    }
    eglMakeCurrent(egl_display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    if(egl_surface != EGL_NO_SURFACE) {
        eglDestroySurface(egl_display, egl_surface);
    }
    if(egl_context != EGL_NO_CONTEXT) {
        eglDestroyContext(egl_display, egl_context);
    }
    eglTerminate(egl_display);
    egl_display = EGL_NO_DISPLAY;
}

namespace {
struct HeadlessDisplay : Display {
    GLuint fbo   = 0;
    GLuint tex   = 0;
    GLuint depth = 0;

    auto swap() -> bool override {
        return true;
    }

    auto event_task() -> coop::Async<void> override {
        co_return;
    }

    ~HeadlessDisplay() {
        if(fbo != 0) {
            glDeleteFramebuffers(1, &fbo);
            glDeleteTextures(1, &tex);
            glDeleteRenderbuffers(1, &depth);
        }
        deinit_egl();
    }
};
} // namespace

auto open_headless_display(const int width, const int height) -> std::unique_ptr<Display> {
    auto d = std::make_unique<HeadlessDisplay>();
    ensure(d->init_egl(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr));
    d->width  = width;
    d->height = height;
    glGenTextures(1, &d->tex);
    glBindTexture(GL_TEXTURE_2D, d->tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glGenFramebuffers(1, &d->fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, d->fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, d->tex, 0);
    glGenRenderbuffers(1, &d->depth);
    glBindRenderbuffer(GL_RENDERBUFFER, d->depth);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT16, width, height);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, d->depth);
    ensure(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE, "offscreen framebuffer incomplete");
    return d;
}
