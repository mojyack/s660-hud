#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <coop/io.hpp>
#include <coop/promise.hpp>
#include <coop/runner.hpp>
#include <coop/single-event.hpp>
#include <fcntl.h>
#include <gbm.h>
#include <linux/input.h>
#include <sys/epoll.h>
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <xf86drm.h>
#include <xf86drmMode.h>

#include "../../util/fd.hpp"
#include "../log.hpp"
#include "display.hpp"

// Direct KMS output: renders into a GBM surface and shows each frame with a
// page flip; the flip-complete event arrives on the DRM fd. Uses the
// connector's current mode (the HU: 720x480), else its preferred one.
// Keyboards are read from evdev, hotplugged (inotify on /dev/input): the
// Bluetooth keyboard of the key control comes and goes with its link.
namespace {
struct FbHolder {
    int      fd;
    uint32_t fb;
};

// anything with keys (any key may be assigned to the key control): keyboards, consumer controls (media keys),
// remotes. Not mice, touch or game pads, whose EV_KEY codes are only buttons (BTN_MISC..KEY_OK, BTN_DPAD_UP..)
auto is_keyboard(const int fd) -> bool {
    auto bits = std::array<uint8_t, KEY_MAX / 8 + 1>();
    if(ioctl(fd, EVIOCGBIT(EV_KEY, bits.size()), bits.data()) < 0) {
        return false;
    }
    for(auto code = 1; code < BTN_DPAD_UP; code += 1) {
        if((code < BTN_MISC || code >= KEY_OK) && (bits[code / 8] & (1 << (code % 8)))) {
            return true;
        }
    }
    return false;
}

auto device_string(const int fd, const unsigned long req) -> std::string {
    auto s = std::array<char, 256>();
    if(ioctl(fd, req, s.data()) < 0) {
        return {};
    }
    return s.data();
}

// on_keyboard's group of an external keyboard's input device; empty for a built-in one (power button, HDMI CEC).
// A Bluetooth device's input devices share its address (uniq), a USB device's its port (phys without "/inputN")
auto keyboard_group(const int fd, const std::string& uniq) -> std::string {
    auto id = input_id();
    if(ioctl(fd, EVIOCGID, &id) < 0 || (id.bustype != BUS_USB && id.bustype != BUS_BLUETOOTH)) {
        return {};
    }
    if(!uniq.empty()) {
        return uniq;
    }
    auto phys = device_string(fd, EVIOCGPHYS(255));
    if(const auto slash = phys.rfind("/input"); slash != std::string::npos) {
        phys.erase(slash);
    }
    return phys;
}

// the HID device's name (/dev/input/NAME's input device's parent), the one name for all its input devices
// ("Free3-C" for "Free3-C Keyboard" and "Free3-C Consumer Control"); empty if it is not HID
auto hid_name(const std::string& name) -> std::string {
    auto in   = std::ifstream("/sys/class/input/" + name + "/device/device/uevent");
    auto line = std::string();
    while(std::getline(in, line)) {
        if(line.starts_with("HID_NAME=")) {
            return line.substr(9);
        }
    }
    return {};
}

struct KmsDisplay : Display {
    int             fd           = -1;
    gbm_device*     gbm          = nullptr;
    gbm_surface*    surface      = nullptr;
    uint32_t        connector_id = 0;
    uint32_t        crtc_id      = 0;
    drmModeModeInfo mode         = {};
    drmModeCrtc*    saved_crtc   = nullptr; // restored on exit
    gbm_bo*         shown        = nullptr; // on screen
    gbm_bo*         pending      = nullptr; // flip queued
    // a mode bigger than the HU's 720x480 (a PC monitor): render the HU panel's
    // 480x272 and let the display controller scale the primary plane by a whole
    // number to the screen, so the monitor shows the panel's pixels (no GPU
    // cost; at 1280x720 rendering at the mode's size was 30 fps)
    uint32_t          plane_id    = 0;              // the CRTC's primary plane, 0: no scaling
    uint32_t          dumb_handle = 0, dumb_fb = 0; // black, mode-sized (show_black); the scaled plane's CRTC fb
    int               dst_x = 0, dst_y = 0, dst_w = 0, dst_h = 0;
    coop::SingleEvent never;

    auto fb_for(gbm_bo* const bo) -> uint32_t {
        if(const auto h = static_cast<FbHolder*>(gbm_bo_get_user_data(bo))) {
            return h->fb;
        }
        auto fb = uint32_t(0);
        if(drmModeAddFB(fd, gbm_bo_get_width(bo), gbm_bo_get_height(bo), 24, 32, gbm_bo_get_stride(bo), gbm_bo_get_handle(bo).u32, &fb) != 0) {
            LOG_ERROR(logger, "drmModeAddFB: {}", strerror(errno));
            return 0;
        }
        gbm_bo_set_user_data(bo, new FbHolder{fd, fb}, [](gbm_bo*, void* const data) {
            const auto h = static_cast<FbHolder*>(data);
            drmModeRmFB(h->fd, h->fb);
            delete h;
        });
        return fb;
    }

    auto on_flip() -> void {
        if(shown != nullptr) {
            gbm_surface_release_buffer(surface, shown);
        }
        shown = std::exchange(pending, nullptr);
        presented.notify();
    }

    auto handle_events() -> void {
        auto ctx              = drmEventContext{};
        ctx.version           = 2;
        ctx.page_flip_handler = [](int, unsigned, unsigned, unsigned, void* const data) {
            static_cast<KmsDisplay*>(data)->on_flip();
        };
        drmHandleEvent(fd, &ctx);
    }

    auto swap() -> bool override {
        ensure(eglSwapBuffers(egl_display, egl_surface), "eglSwapBuffers: 0x{:x}", eglGetError());
        const auto bo = gbm_surface_lock_front_buffer(surface);
        ensure(bo != nullptr, "gbm_surface_lock_front_buffer");
        const auto fb = fb_for(bo);
        if(shown == nullptr) {
            // first frame: set the mode
            auto r = drmModeSetCrtc(fd, crtc_id, plane_id != 0 ? dumb_fb : fb, 0, 0, &connector_id, 1, &mode);
            if(r == 0 && plane_id != 0) {
                r = drmModeSetPlane(fd, plane_id, crtc_id, fb, 0, dst_x, dst_y, uint32_t(dst_w), uint32_t(dst_h), 0, 0, uint32_t(width) << 16, uint32_t(height) << 16);
            }
            shown = bo;
            presented.notify();
            ensure(r == 0, "drmModeSetCrtc: {}", strerror(errno));
            return true;
        }
        if(fb == 0 || drmModePageFlip(fd, crtc_id, fb, DRM_MODE_PAGE_FLIP_EVENT, this) != 0) {
            LOG_ERROR(logger, "drmModePageFlip: {}", strerror(errno));
            gbm_surface_release_buffer(surface, bo);
            presented.notify(); // keep the render loop going
            return false;
        }
        pending = bo;
        return true;
    }

    auto flip_task() -> coop::Async<void> {
        while(true) {
            const auto r = co_await coop::wait_for_file(fd, true, false);
            if(r.error) {
                LOG_ERROR(logger, "drm fd error");
                co_return;
            }
            handle_events();
        }
    }

    // an input device read as a keyboard
    struct Keyboard {
        std::string    node; // eventN
        std::string    dev;  // its name
        std::string    group, label;
        FileDescriptor fd;
    };
    // one task reads them all (an epoll set: the inotify fd and every keyboard): a coop task does not run while
    // it has children, so the keyboards cannot be tasks of the hotplug watch
    std::vector<std::unique_ptr<Keyboard>> keyboards;
    FileDescriptor                         epfd;

    // starts reading /dev/input/NAME if it is a keyboard not read yet
    auto add_keyboard(const std::string& name) -> void {
        if(!name.starts_with("event") || std::ranges::contains(keyboards, name, [](const auto& k) { return k->node; })) {
            return;
        }
        const auto path = "/dev/input/" + name;
        auto       kfd  = FileDescriptor(open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC));
        if(kfd.as_handle() < 0 || !is_keyboard(kfd.as_handle())) {
            return;
        }
        auto k = std::make_unique<Keyboard>(Keyboard{.node = name, .fd = std::move(kfd)});
        auto e = epoll_event{.events = EPOLLIN, .data = {.ptr = k.get()}};
        if(epoll_ctl(epfd.as_handle(), EPOLL_CTL_ADD, k->fd.as_handle(), &e) != 0) {
            LOG_ERROR(logger, "kms: epoll_ctl {}: {}", name, strerror(errno));
            return;
        }
        // uniq: a Bluetooth device's address (hidp, uhid from bluetoothd)
        k->dev          = device_string(k->fd.as_handle(), EVIOCGNAME(255));
        const auto uniq = device_string(k->fd.as_handle(), EVIOCGUNIQ(255));
        k->group        = keyboard_group(k->fd.as_handle(), uniq);
        auto hid        = hid_name(name);
        k->label        = hid.empty() ? k->dev : std::move(hid);
        LOG_INFO(logger, "kms: keyboard {} ({}{}{})", name, k->dev, uniq.empty() ? "" : ", ", uniq);
        const auto& kb = *keyboards.emplace_back(std::move(k));
        if(!kb.group.empty() && on_keyboard) {
            on_keyboard(kb.group, kb.label, true);
        }
    }

    // reads k's events; false when it is gone (unplugged)
    auto read_keyboard(const Keyboard& k) -> bool {
        while(true) {
            auto       ev = std::array<input_event, 16>();
            const auto n  = read(k.fd.as_handle(), ev.data(), sizeof(ev));
            if(n < 0) {
                return errno == EAGAIN;
            }
            for(auto i = 0; i < n / int(sizeof(input_event)); i += 1) {
                if(ev[i].type == EV_KEY && ev[i].value != 2 && on_key) { // 2: auto repeat
                    on_key(ev[i].code, ev[i].value == 1);
                }
            }
        }
    }

    auto remove_keyboard(const Keyboard* const k) -> void {
        const auto it = std::ranges::find(keyboards, k, [](const auto& p) { return p.get(); });
        if(it == keyboards.end()) {
            return;
        }
        auto gone = std::move(*it);
        keyboards.erase(it);
        epoll_ctl(epfd.as_handle(), EPOLL_CTL_DEL, gone->fd.as_handle(), nullptr);
        LOG_INFO(logger, "kms: keyboard {} ({}) gone", gone->node, gone->dev);
        if(!gone->group.empty() && on_keyboard) {
            on_keyboard(gone->group, gone->label, false);
        }
    }

    // starts watching /dev/input once it exists (devtmpfs makes it with the first input device: in the car, the
    // Bluetooth keyboard after boot), then reads the keyboards in it. IN_ATTRIB too: with udev a new node may be unreadable at IN_CREATE
    auto watch_input(const int ifd, int& wd) -> void {
        if(wd >= 0) {
            return;
        }
        wd = inotify_add_watch(ifd, "/dev/input", IN_CREATE | IN_ATTRIB);
        if(wd < 0) {
            return;
        }
        auto ec = std::error_code();
        for(const auto& e : std::filesystem::directory_iterator("/dev/input", ec)) {
            add_keyboard(e.path().filename().string());
        }
    }

    // inotify events: new nodes in /dev/input (and /dev/input itself); false if it failed
    auto read_inotify(const int ifd, const int wd_dev, int& wd_input) -> bool {
        auto buf = std::array<char, 4096>();
        while(true) {
            const auto n = read(ifd, buf.data(), buf.size());
            if(n < 0) {
                return errno == EAGAIN;
            }
            for(auto p = 0; p < n;) {
                const auto& e = *reinterpret_cast<const inotify_event*>(buf.data() + p);
                p += sizeof(inotify_event) + e.len;
                const auto name = std::string_view(e.len > 0 ? e.name : "");
                if(e.wd == wd_dev && name == "input") {
                    watch_input(ifd, wd_input);
                } else if(e.wd == wd_input && wd_input >= 0) {
                    add_keyboard(std::string(name));
                }
            }
        }
    }

    auto input_task() -> coop::Async<void> {
        epfd                = FileDescriptor(epoll_create1(EPOLL_CLOEXEC));
        const auto ifd      = FileDescriptor(inotify_init1(IN_NONBLOCK | IN_CLOEXEC));
        const auto wd_dev   = inotify_add_watch(ifd.as_handle(), "/dev", IN_CREATE);
        auto       wd_input = -1;
        auto       ie       = epoll_event{.events = EPOLLIN, .data = {.ptr = nullptr}}; // nullptr: the inotify fd
        if(epfd.as_handle() < 0 || (wd_dev >= 0 && epoll_ctl(epfd.as_handle(), EPOLL_CTL_ADD, ifd.as_handle(), &ie) != 0)) {
            LOG_ERROR(logger, "kms: no keyboards: {}", strerror(errno));
            co_return;
        }
        // the watches before the scan: a node made in between is seen by both (add_keyboard takes it once)
        watch_input(ifd.as_handle(), wd_input);
        LOG_INFO(logger, "kms: {} keyboard(s)", keyboards.size());
        if(wd_dev < 0) {
            LOG_ERROR(logger, "kms: no keyboard hotplug: {}", strerror(errno));
        }
        auto evs = std::array<epoll_event, 16>();
        while(true) {
            co_await coop::wait_for_file(epfd.as_handle(), true, false);
            const auto n = epoll_wait(epfd.as_handle(), evs.data(), int(evs.size()), 0);
            for(auto i = 0; i < n; i += 1) {
                auto* const k = static_cast<const Keyboard*>(evs[i].data.ptr);
                if(k == nullptr) {
                    if(!read_inotify(ifd.as_handle(), wd_dev, wd_input)) {
                        LOG_ERROR(logger, "kms: inotify failed");
                        epoll_ctl(epfd.as_handle(), EPOLL_CTL_DEL, ifd.as_handle(), nullptr);
                    }
                } else if(!std::ranges::contains(keyboards, k, [](const auto& p) { return p.get(); })) {
                    continue; // removed by an earlier event of this batch
                } else if((evs[i].events & (EPOLLERR | EPOLLHUP)) != 0 || !read_keyboard(*k)) {
                    remove_keyboard(k);
                }
            }
        }
    }

    auto event_task() -> coop::Async<void> override {
        auto& runner = *(co_await coop::reveal_runner());
        runner.push_dependent_task(flip_task());
        runner.push_dependent_task(input_task());
        co_await never; // the children do the work; cancelled with them
    }

    ~KmsDisplay() {
        if(pending != nullptr) {
            handle_events(); // wait for the queued flip (blocking, at exit only)
        }
        if(saved_crtc != nullptr) {
            drmModeSetCrtc(fd, saved_crtc->crtc_id, saved_crtc->buffer_id, saved_crtc->x, saved_crtc->y, &connector_id, 1, &saved_crtc->mode);
            drmModeFreeCrtc(saved_crtc);
        }
        if(dumb_fb != 0) {
            drmModeRmFB(fd, dumb_fb);
            auto req = drm_mode_destroy_dumb{.handle = dumb_handle};
            drmIoctl(fd, DRM_IOCTL_MODE_DESTROY_DUMB, &req);
        }
        if(shown != nullptr) {
            gbm_surface_release_buffer(surface, shown);
        }
        deinit_egl();
        if(surface != nullptr) {
            gbm_surface_destroy(surface);
        }
        if(gbm != nullptr) {
            gbm_device_destroy(gbm);
        }
        if(fd >= 0) {
            close(fd);
        }
    }
};

// pick connector, mode and CRTC on an opened card; false if nothing is connected
auto pick_output(KmsDisplay& d) -> bool {
    const auto res = drmModeGetResources(d.fd);
    if(res == nullptr) {
        return false;
    }
    auto found = false;
    for(auto i = 0; i < res->count_connectors && !found; i += 1) {
        const auto conn = drmModeGetConnector(d.fd, res->connectors[i]);
        if(conn == nullptr) {
            continue;
        }
        if(conn->connection == DRM_MODE_CONNECTED && conn->count_modes > 0) {
            d.connector_id = conn->connector_id;
            // keep the mode that is already set (what the HU negotiated)
            if(const auto enc = conn->encoder_id != 0 ? drmModeGetEncoder(d.fd, conn->encoder_id) : nullptr) {
                if(const auto crtc = enc->crtc_id != 0 ? drmModeGetCrtc(d.fd, enc->crtc_id) : nullptr) {
                    if(crtc->mode_valid) {
                        d.crtc_id = crtc->crtc_id;
                        d.mode    = crtc->mode;
                    }
                    drmModeFreeCrtc(crtc);
                }
                drmModeFreeEncoder(enc);
            }
            if(d.crtc_id == 0) {
                d.mode = conn->modes[0];
                for(auto m = 0; m < conn->count_modes; m += 1) {
                    if(conn->modes[m].type & DRM_MODE_TYPE_PREFERRED) {
                        d.mode = conn->modes[m];
                        break;
                    }
                }
                for(auto e = 0; e < conn->count_encoders && d.crtc_id == 0; e += 1) {
                    const auto enc = drmModeGetEncoder(d.fd, conn->encoders[e]);
                    if(enc == nullptr) {
                        continue;
                    }
                    for(auto c = 0; c < res->count_crtcs; c += 1) {
                        if(enc->possible_crtcs & (1u << c)) {
                            d.crtc_id = res->crtcs[c];
                            break;
                        }
                    }
                    drmModeFreeEncoder(enc);
                }
            }
            // $NAV_DRM_MODE=WxH: the HU's 720x480 on a PC monitor (its first mode of that name)
            if(const auto want = std::getenv("NAV_DRM_MODE"); want != nullptr && want[0] != '\0') {
                for(auto m = 0; m < conn->count_modes; m += 1) {
                    if(std::strcmp(conn->modes[m].name, want) == 0) {
                        d.mode = conn->modes[m];
                        break;
                    }
                }
            }
            found = d.crtc_id != 0;
        }
        drmModeFreeConnector(conn);
    }
    drmModeFreeResources(res);
    return found;
}
} // namespace

// the HU's mode (HDMI) and its panel (what the app renders on a bigger screen:
// the HU scales the 720x480 signal down to the 480x272 panel, docs/protocol-spec.md)
constexpr auto hu_w = 720, hu_h = 480;
constexpr auto panel_w = 480, panel_h = 272;

// a black, mode-sized framebuffer (dumb buffers come zeroed), shown at once:
// the HDMI sink (HU, monitor) takes 1-3 s to lock onto a new signal, so start
// that before the GL driver and the app's loading, not with the first frame
// (the HUD opening played unseen). The first frame keeps the same mode, so the
// sink does not resync. On failure the first frame sets the mode.
static auto show_black(KmsDisplay& d) -> void {
    auto req = drm_mode_create_dumb{.height = d.mode.vdisplay, .width = d.mode.hdisplay, .bpp = 32};
    if(drmIoctl(d.fd, DRM_IOCTL_MODE_CREATE_DUMB, &req) != 0) {
        LOG_WARN(logger, "kms: create dumb: {}", strerror(errno));
        return;
    }
    d.dumb_handle = req.handle;
    if(drmModeAddFB(d.fd, req.width, req.height, 24, 32, req.pitch, req.handle, &d.dumb_fb) != 0) {
        LOG_WARN(logger, "kms: drmModeAddFB: {}", strerror(errno));
        return;
    }
    if(drmModeSetCrtc(d.fd, d.crtc_id, d.dumb_fb, 0, 0, &d.connector_id, 1, &d.mode) != 0) {
        LOG_WARN(logger, "kms: early drmModeSetCrtc: {}", strerror(errno));
    }
}

// a 480x272 framebuffer on the primary plane, scaled by a whole number and
// centred on the screen; on failure the framebuffer stays mode-sized
static auto setup_scaling(KmsDisplay& d) -> void {
    drmSetClientCap(d.fd, DRM_CLIENT_CAP_UNIVERSAL_PLANES, 1);
    auto crtc_index = -1;
    if(const auto res = drmModeGetResources(d.fd)) {
        for(auto i = 0; i < res->count_crtcs; i += 1) {
            if(res->crtcs[i] == d.crtc_id) {
                crtc_index = i;
            }
        }
        drmModeFreeResources(res);
    }
    if(const auto planes = crtc_index >= 0 ? drmModeGetPlaneResources(d.fd) : nullptr) {
        for(auto i = 0u; i < planes->count_planes && d.plane_id == 0; i += 1) {
            const auto plane = drmModeGetPlane(d.fd, planes->planes[i]);
            if(plane == nullptr) {
                continue;
            }
            if(plane->possible_crtcs & (1u << crtc_index)) {
                if(const auto props = drmModeObjectGetProperties(d.fd, plane->plane_id, DRM_MODE_OBJECT_PLANE)) {
                    for(auto p = 0u; p < props->count_props; p += 1) {
                        const auto prop = drmModeGetProperty(d.fd, props->props[p]);
                        if(prop != nullptr && std::strcmp(prop->name, "type") == 0 && props->prop_values[p] == DRM_PLANE_TYPE_PRIMARY) {
                            d.plane_id = plane->plane_id;
                        }
                        drmModeFreeProperty(prop);
                    }
                    drmModeFreeObjectProperties(props);
                }
            }
            drmModeFreePlane(plane);
        }
        drmModeFreePlaneResources(planes);
    }
    if(d.plane_id == 0 || d.dumb_fb == 0) {
        LOG_WARN(logger, "kms: no plane scaling, rendering at {}x{}", d.width, d.height);
        d.plane_id = 0;
        return;
    }
    // a whole number: a fractional scale steps the panel's pixels 1, 2, 1, 2
    // screen px, so anything moving by whole panel px (map labels) shakes
    const auto k = std::max(1, std::min(d.width / panel_w, d.height / panel_h));
    d.dst_w      = panel_w * k;
    d.dst_h      = panel_h * k;
    d.dst_x      = (d.width - d.dst_w) / 2;
    d.dst_y      = (d.height - d.dst_h) / 2;
    d.width      = panel_w;
    d.height     = panel_h;
    d.scaled     = true;
    LOG_INFO(logger, "kms: rendering {}x{}, scaled by plane {} to {}x{}+{}+{}", d.width, d.height, d.plane_id, d.dst_w, d.dst_h, d.dst_x, d.dst_y);
}

auto open_kms_display() -> std::unique_ptr<Display> {
    auto d = std::make_unique<KmsDisplay>();

    // $NAV_DRM_CARD, else the first card with a connected output
    auto cards = std::vector<std::string>();
    if(const auto e = std::getenv("NAV_DRM_CARD"); e != nullptr && e[0] != '\0') {
        cards.push_back(e);
    } else {
        for(auto i = 0; i < 16; i += 1) {
            cards.push_back("/dev/dri/card" + std::to_string(i));
        }
    }
    auto card = std::string();
    for(const auto& path : cards) {
        if(!std::filesystem::exists(path)) {
            continue;
        }
        d->fd = open(path.c_str(), O_RDWR | O_CLOEXEC);
        if(d->fd >= 0 && pick_output(*d)) {
            card = path;
            break;
        }
        if(d->fd >= 0) {
            close(d->fd);
            d->fd = -1;
        }
    }
    ensure(!card.empty(), "no DRM card with a connected output (is HDMI plugged in? access to /dev/dri: 'video' group)");
    ensure(drmIsMaster(d->fd) || drmSetMaster(d->fd) == 0,
           "{}: not DRM master (another compositor or app is using it: stop sway / hud first)", card);
    d->saved_crtc = drmModeGetCrtc(d->fd, d->crtc_id);
    d->width      = d->mode.hdisplay;
    d->height     = d->mode.vdisplay;
    show_black(*d);
    if(d->width > hu_w || d->height > hu_h) {
        setup_scaling(*d);
    }
    LOG_INFO(logger, "kms: {} connector {} crtc {} mode {}x{}@{}", card, d->connector_id, d->crtc_id, d->mode.hdisplay, d->mode.vdisplay, d->mode.vrefresh);

    d->gbm = gbm_create_device(d->fd);
    ensure(d->gbm != nullptr, "gbm_create_device");
    d->surface = gbm_surface_create(d->gbm, d->width, d->height, GBM_FORMAT_XRGB8888, GBM_BO_USE_SCANOUT | GBM_BO_USE_RENDERING);
    ensure(d->surface != nullptr, "gbm_surface_create");
    ensure(d->init_egl(EGL_PLATFORM_GBM_KHR, d->gbm, d->surface, GBM_FORMAT_XRGB8888));

    return d;
}
