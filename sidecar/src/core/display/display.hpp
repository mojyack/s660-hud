#pragma once
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

#include <EGL/egl.h>
#include <coop/generator.hpp>
#include <coop/single-event.hpp>

// A GLES2 context on some output, with frame pacing as an event instead of a
// blocking swap: swap() returns at once, and `presented` is notified when that
// frame reached the screen (KMS page flip / Wayland frame callback). The render
// loop co_awaits it, so the runner thread never blocks on vsync.
//
//   kms      direct to a DRM output (the HU / target), GBM + EGL, page-flip events
//   wayland  a window (sway, for development), wl_surface.frame callbacks
//   headless offscreen FBO (EGL surfaceless), no pacing
struct Display {
    int width  = 0; // current output framebuffer size, px
    int height = 0;
    // the output scales the framebuffer to the screen itself (KMS plane on a
    // big monitor): draw the canvas stretched over the whole framebuffer
    bool scaled = false;

    coop::SingleEvent                                presented;
    std::function<void(uint32_t code, bool pressed)> on_key;   // linux input key code (KEY_*), press / release
    std::function<void()>                            on_close; // window closed by the user
    // an external keyboard's input device (USB, Bluetooth) started / stopped being read (kms only).
    // group: the physical device (a Bluetooth address, or the USB port), shared by its input devices;
    // name: the device's (the HID name, e.g. "Free3-C" for "Free3-C Keyboard")
    std::function<void(const std::string& group, const std::string& name, bool present)> on_keyboard;

    EGLDisplay egl_display = EGL_NO_DISPLAY;
    EGLContext egl_context = EGL_NO_CONTEXT;
    EGLSurface egl_surface = EGL_NO_SURFACE;

    // show the frame just rendered; non-blocking
    virtual auto swap() -> bool = 0;
    // dispatches the output's events (flips, input) until cancelled
    virtual auto event_task() -> coop::Async<void> = 0;

    // create the GLES2 context on egl_display; native_window == nullptr: no surface
    auto init_egl(EGLenum platform, void* native_display, void* native_window, EGLint visual_id = 0) -> bool;
    auto deinit_egl() -> void;

    virtual ~Display() = default;
};

auto open_headless_display(int width, int height) -> std::unique_ptr<Display>;
auto open_kms_display() -> std::unique_ptr<Display>;
auto open_wayland_display(int width, int height) -> std::unique_ptr<Display>;
