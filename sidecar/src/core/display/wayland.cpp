#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <coop/io.hpp>
#include <coop/promise.hpp>
#include <unistd.h>

#include "../../towl/compositor.hpp"
#include "../../towl/display.hpp"
#include "../../towl/egl.hpp"
#include "../../towl/registry.hpp"
#include "../../towl/seat.hpp"
#include "../../towl/xdg-wm-base.hpp"
#include "../log.hpp"
#include "display.hpp"

// A Wayland window (development on sway), on towl. Frames are paced by
// wl_surface.frame callbacks with eglSwapInterval(0), so eglSwapBuffers never
// waits for vsync; all events arrive on the display fd. Keys are evdev codes
// from wl_keyboard (the keymap is ignored: only a few letter keys are used).
namespace {
struct WaylandDisplay : Display,
                        towl::SurfaceCallbacks,
                        towl::XDGSurfaceCallbacks,
                        towl::XDGToplevelCallbacks,
                        towl::KeyboardCallbacks {
    // declaration order = reverse destruction order
    towl::Display          wl;
    towl::Registry         registry = wl.get_registry();
    towl::CompositorBinder compositor_binder{4};
    towl::XDGWMBaseBinder  wm_base_binder{1};
    towl::SeatBinder       seat_binder{5, this, nullptr, nullptr};
    towl::Surface          surface;
    towl::XDGSurface       xsurface;
    towl::XDGToplevel      toplevel;
    towl::EGLWindow        egl_window;
    int                    config_w   = 0; // size from the last toplevel configure (0: our choice)
    int                    config_h   = 0;
    bool                   configured = false;

    auto swap() -> bool override {
        // request the frame callback, then let eglSwapBuffers commit it
        surface.set_frame();
        ensure(eglSwapBuffers(egl_display, egl_surface), "eglSwapBuffers: 0x{:x}", eglGetError());
        wl.flush();
        return true;
    }

    auto event_task() -> coop::Async<void> override {
        // never block in libwayland: Mesa's eglSwapBuffers reads the same fd, so the
        // data that woke us may be gone by now (wl_display_dispatch then waited for
        // a frame callback that only comes after the next swap: the loop froze).
        // Take a read intent, wait in coop, read, dispatch (as gawl)
        while(true) {
            auto intent = wl.obtain_read_intent(); // dispatches what is queued already
            wl.flush();
            const auto r = co_await coop::wait_for_file(wl.get_fd(), true, false);
            intent.read();
            if(r.error || !wl.dispatch_pending()) {
                LOG_ERROR(logger, "wayland: connection lost");
                if(on_close) {
                    on_close();
                }
                co_return;
            }
        }
    }

    auto on_wl_surface_frame() -> void override {
        presented.notify();
    }

    auto on_xdg_surface_configure() -> void override {
        configured = true;
        if(config_w > 0 && config_h > 0 && (config_w != width || config_h != height)) {
            width  = config_w;
            height = config_h;
            if(egl_window.native() != nullptr) {
                egl_window.resize(width, height, 0, 0);
            }
        }
    }

    auto on_xdg_toplevel_configure(const int w, const int h) -> void override {
        config_w = w;
        config_h = h;
    }

    auto on_xdg_toplevel_close() -> void override {
        if(on_close) {
            on_close();
        }
    }

    auto on_wl_keyboard_keymap(uint32_t, const int32_t fd, uint32_t) -> void override {
        close(fd);
    }

    auto on_wl_keyboard_key(const uint32_t key, const uint32_t state) -> void override {
        if(state == WL_KEYBOARD_KEY_STATE_PRESSED && on_key) {
            on_key(key);
        }
    }

    ~WaylandDisplay() {
        deinit_egl();
    }
};

template <class T>
auto first_interface(towl::impl::InterfaceBinder& binder) -> T* {
    return binder.interfaces.empty() ? nullptr : static_cast<T*>(binder.interfaces[0].get());
}
} // namespace

auto open_wayland_display(const int width, const int height) -> std::unique_ptr<Display> {
    auto d = std::make_unique<WaylandDisplay>();
    d->registry.set_binders({&d->compositor_binder, &d->wm_base_binder, &d->seat_binder});
    ensure(d->wl.roundtrip());
    unwrap_mut(compositor, first_interface<towl::Compositor>(d->compositor_binder), "compositor lacks wl_compositor");
    unwrap_mut(wm_base, first_interface<towl::XDGWMBase>(d->wm_base_binder), "compositor lacks xdg_wm_base");

    d->surface = compositor.create_surface();
    ensure(d->surface.init(d.get()));
    d->xsurface = wm_base.create_xdg_surface(d->surface.native());
    ensure(d->xsurface.init(d.get()));
    d->toplevel = d->xsurface.create_xdg_toplevel();
    ensure(d->toplevel.init(d.get()));
    d->toplevel.set_title("sidecar");
    d->toplevel.set_app_id("sidecar");
    d->width  = width;
    d->height = height;
    d->surface.commit();
    while(!d->configured) { // startup only: wait for the first configure
        ensure(d->wl.dispatch());
    }

    d->egl_window = towl::EGLWindow(d->surface.native(), d->width, d->height);
    ensure(d->egl_window.native() != nullptr);
    ensure(d->init_egl(EGL_PLATFORM_WAYLAND_KHR, d->wl.native(), d->egl_window.native()));
    ensure(eglSwapInterval(d->egl_display, 0)); // swaps never block; frame callbacks pace
    LOG_INFO(logger, "wayland: window {}x{}", d->width, d->height);
    return d;
}
