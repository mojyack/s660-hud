#include <algorithm>
#include <string_view>

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <coop/io.hpp>
#include <coop/promise.hpp>
#include <unistd.h>
#include <wayland-client.h>
#include <wayland-egl.h>

#include "../log.hpp"
#include "display.hpp"
#include "xdg-shell-client-protocol.h"

// A Wayland window (development on sway). Frames are paced by wl_surface.frame
// callbacks with eglSwapInterval(0), so eglSwapBuffers never waits for vsync;
// all events arrive on the display fd. Keys are evdev codes from wl_keyboard
// (the keymap is ignored: only a few letter keys are used).
namespace {
struct WaylandDisplay : Display {
    wl_display*    display    = nullptr;
    wl_registry*   registry   = nullptr;
    wl_compositor* compositor = nullptr;
    xdg_wm_base*   wm_base    = nullptr;
    wl_seat*       seat       = nullptr;
    wl_keyboard*   keyboard   = nullptr;
    wl_surface*    surface    = nullptr;
    xdg_surface*   xsurface   = nullptr;
    xdg_toplevel*  toplevel   = nullptr;
    wl_egl_window* egl_window = nullptr;
    int            config_w   = 0; // size from the last toplevel configure (0: our choice)
    int            config_h   = 0;
    bool           configured = false;
    wl_callback*   frame_cb   = nullptr; // requested, not yet done

    static const wl_callback_listener  frame_listener;
    static const wl_keyboard_listener  keyboard_listener;
    static const wl_seat_listener      seat_listener;
    static const xdg_wm_base_listener  wm_base_listener;
    static const wl_registry_listener  registry_listener;
    static const xdg_surface_listener  xsurface_listener;
    static const xdg_toplevel_listener toplevel_listener;
    auto                               swap() -> bool override {
        // request the frame callback, then let eglSwapBuffers commit it
        frame_cb = wl_surface_frame(surface);
        wl_callback_add_listener(frame_cb, &frame_listener, this);
        ensure(eglSwapBuffers(egl_display, egl_surface), "eglSwapBuffers: 0x{:x}", eglGetError());
        wl_display_flush(display);
        return true;
    }

    auto event_task() -> coop::Async<void> override {
        const auto fd = wl_display_get_fd(display);
        while(true) {
            wl_display_dispatch_pending(display);
            wl_display_flush(display);
            const auto r = co_await coop::wait_for_file(fd, true, false);
            if(r.error || wl_display_dispatch(display) < 0) {
                LOG_ERROR(logger, "wayland: connection lost");
                if(on_close) {
                    on_close();
                }
                co_return;
            }
        }
    }

    ~WaylandDisplay() {
        if(frame_cb != nullptr) {
            wl_callback_destroy(frame_cb);
        }
        deinit_egl();
        if(egl_window != nullptr) {
            wl_egl_window_destroy(egl_window);
        }
        if(toplevel != nullptr) {
            xdg_toplevel_destroy(toplevel);
        }
        if(xsurface != nullptr) {
            xdg_surface_destroy(xsurface);
        }
        if(surface != nullptr) {
            wl_surface_destroy(surface);
        }
        if(keyboard != nullptr) {
            wl_keyboard_destroy(keyboard);
        }
        if(seat != nullptr) {
            wl_seat_destroy(seat);
        }
        if(wm_base != nullptr) {
            xdg_wm_base_destroy(wm_base);
        }
        if(compositor != nullptr) {
            wl_compositor_destroy(compositor);
        }
        if(registry != nullptr) {
            wl_registry_destroy(registry);
        }
        if(display != nullptr) {
            wl_display_disconnect(display);
        }
    }
};

const wl_callback_listener WaylandDisplay::frame_listener = {
    .done = [](void* const data, wl_callback* const cb, uint32_t) {
        auto& self = *static_cast<WaylandDisplay*>(data);
        wl_callback_destroy(cb);
        self.frame_cb = nullptr;
        self.presented.notify();
    },
};

const wl_keyboard_listener WaylandDisplay::keyboard_listener = {
    .keymap      = [](void*, wl_keyboard*, uint32_t, const int fd, uint32_t) { close(fd); },
    .enter       = [](void*, wl_keyboard*, uint32_t, wl_surface*, wl_array*) {},
    .leave       = [](void*, wl_keyboard*, uint32_t, wl_surface*) {},
    .key         = [](void* const data, wl_keyboard*, uint32_t, uint32_t, const uint32_t key, const uint32_t state) {
        auto& self = *static_cast<WaylandDisplay*>(data);
        if(state == WL_KEYBOARD_KEY_STATE_PRESSED && self.on_key) {
            self.on_key(key);
        } },
    .modifiers   = [](void*, wl_keyboard*, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) {},
    .repeat_info = [](void*, wl_keyboard*, int32_t, int32_t) {},
};

const wl_seat_listener WaylandDisplay::seat_listener = {
    .capabilities = [](void* const data, wl_seat* const seat, const uint32_t caps) {
        auto& self = *static_cast<WaylandDisplay*>(data);
        if((caps & WL_SEAT_CAPABILITY_KEYBOARD) && self.keyboard == nullptr) {
            self.keyboard = wl_seat_get_keyboard(seat);
            wl_keyboard_add_listener(self.keyboard, &keyboard_listener, data);
        } },
    .name         = [](void*, wl_seat*, const char*) {},
};

const xdg_wm_base_listener WaylandDisplay::wm_base_listener = {
    .ping = [](void*, xdg_wm_base* const base, const uint32_t serial) { xdg_wm_base_pong(base, serial); },
};

const wl_registry_listener WaylandDisplay::registry_listener = {
    .global        = [](void* const data, wl_registry* const reg, const uint32_t name, const char* const iface, const uint32_t version) {
        auto& self = *static_cast<WaylandDisplay*>(data);
        if(std::string_view(iface) == wl_compositor_interface.name) {
            self.compositor = static_cast<wl_compositor*>(wl_registry_bind(reg, name, &wl_compositor_interface, 4));
        } else if(std::string_view(iface) == xdg_wm_base_interface.name) {
            self.wm_base = static_cast<xdg_wm_base*>(wl_registry_bind(reg, name, &xdg_wm_base_interface, 1));
            xdg_wm_base_add_listener(self.wm_base, &wm_base_listener, data);
        } else if(std::string_view(iface) == wl_seat_interface.name && self.seat == nullptr) {
            self.seat = static_cast<wl_seat*>(wl_registry_bind(reg, name, &wl_seat_interface, std::min(version, 5u)));
            wl_seat_add_listener(self.seat, &seat_listener, data);
        } },
    .global_remove = [](void*, wl_registry*, uint32_t) {},
};

const xdg_surface_listener WaylandDisplay::xsurface_listener = {
    .configure = [](void* const data, xdg_surface* const xs, const uint32_t serial) {
        auto& self = *static_cast<WaylandDisplay*>(data);
        xdg_surface_ack_configure(xs, serial);
        self.configured = true;
        if(self.config_w > 0 && self.config_h > 0 && (self.config_w != self.width || self.config_h != self.height)) {
            self.width  = self.config_w;
            self.height = self.config_h;
            if(self.egl_window != nullptr) {
                wl_egl_window_resize(self.egl_window, self.width, self.height, 0, 0);
            }
        }
    },
};

const xdg_toplevel_listener WaylandDisplay::toplevel_listener = {
    .configure        = [](void* const data, xdg_toplevel*, const int32_t w, const int32_t h, wl_array*) {
        auto& self    = *static_cast<WaylandDisplay*>(data);
        self.config_w = w;
        self.config_h = h; },
    .close            = [](void* const data, xdg_toplevel*) {
        auto& self = *static_cast<WaylandDisplay*>(data);
        if(self.on_close) {
            self.on_close();
        } },
    .configure_bounds = [](void*, xdg_toplevel*, int32_t, int32_t) {},
    .wm_capabilities  = [](void*, xdg_toplevel*, wl_array*) {},
};
} // namespace

auto open_wayland_display(const int width, const int height, const bool fullscreen) -> std::unique_ptr<Display> {
    auto d     = std::make_unique<WaylandDisplay>();
    d->display = wl_display_connect(nullptr);
    ensure(d->display != nullptr, "cannot connect to the wayland display (WAYLAND_DISPLAY)");
    d->registry = wl_display_get_registry(d->display);
    wl_registry_add_listener(d->registry, &WaylandDisplay::registry_listener, d.get());
    ensure(wl_display_roundtrip(d->display) >= 0);
    ensure(d->compositor != nullptr && d->wm_base != nullptr, "compositor lacks wl_compositor / xdg_wm_base");

    d->surface  = wl_compositor_create_surface(d->compositor);
    d->xsurface = xdg_wm_base_get_xdg_surface(d->wm_base, d->surface);
    xdg_surface_add_listener(d->xsurface, &WaylandDisplay::xsurface_listener, d.get());
    d->toplevel = xdg_surface_get_toplevel(d->xsurface);
    xdg_toplevel_add_listener(d->toplevel, &WaylandDisplay::toplevel_listener, d.get());
    xdg_toplevel_set_title(d->toplevel, "s660-hud");
    xdg_toplevel_set_app_id(d->toplevel, "s660-hud");
    if(fullscreen) {
        xdg_toplevel_set_fullscreen(d->toplevel, nullptr);
    }
    d->width  = width;
    d->height = height;
    wl_surface_commit(d->surface);
    while(!d->configured) { // startup only: wait for the first configure
        ensure(wl_display_dispatch(d->display) >= 0);
    }

    d->egl_window = wl_egl_window_create(d->surface, d->width, d->height);
    ensure(d->egl_window != nullptr);
    ensure(d->init_egl(EGL_PLATFORM_WAYLAND_KHR, d->display, d->egl_window));
    ensure(eglSwapInterval(d->egl_display, 0)); // swaps never block; frame callbacks pace
    LOG_INFO(logger, "wayland: window {}x{}{}", d->width, d->height, fullscreen ? " (fullscreen)" : "");
    return d;
}
