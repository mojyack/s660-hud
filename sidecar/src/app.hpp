#pragma once
#include <array>
#include <csignal>
#include <cstdint>
#include <future>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <coop/generator.hpp>
#include <coop/task-handle.hpp>
#include <linux/input-event-codes.h>

#include "args.hpp"
#include "core/anim.hpp"
#include "core/display/display.hpp"
#include "core/render/renderer.hpp"
#include "core/render/text.hpp"
#include "core/sound.hpp"
#include "hud/hud-screen.hpp"
#include "key-feedback.hpp"
#include "key-gesture.hpp"
#include "music/music-screen.hpp"
#include "music/stream.hpp"
#include "nav/clock.hpp"
#include "nav/nav-screen.hpp"
#include "phone/phone-api.hpp"
#include "util/fd.hpp"
#include "vehicle/ftavn-feed.hpp"
#include "vehicle/noise-gain.hpp"
#include "vehicle/session-log.hpp"

// SIGINT / SIGTERM: blocked in every thread (main), read from a signalfd (App::signal_task)
inline auto quit_signals() -> sigset_t {
    auto mask = sigset_t();
    sigemptyset(&mask);
    sigaddset(&mask, SIGINT);
    sigaddset(&mask, SIGTERM);
    return mask;
}

// the screens on the HU
enum class Screen {
    hud,
    nav,
    music,
};
constexpr auto screen_names = std::array{"hud", "nav", "music"};
constexpr auto hu_auto_name = "auto"; // App::hu_mode nullopt

// The application: owns the output (display, renderer, text, sound), the
// simulation clock, and the screens, and runs the main loop in either
// on-screen (real-time, paced by the display) or headless (fixed-step,
// offscreen) mode. Also --script, recording and --stats.
struct App {
    Options opts;

    std::unique_ptr<Display>  display;
    bool                      stretch = false; // canvas stretched to the output (kms, none), else fitted keeping the aspect ratio
    FileDescriptor            signal_fd;       // SIGINT / SIGTERM (blocked in main)
    coop::TaskHandle          display_events;
    coop::TaskHandle          signal_events;
    std::unique_ptr<Renderer> renderer;
    TextCache                 text;
    Sound                     sound;
    SimClock                  clock;
    NavScreen                 nav;
    Toasts                    toasts;
    double                    real_now       = 0;  // real seconds since start (the sum of real_dt; headless: frame time)
    uint64_t                  share_toast    = 0;  // the toast of phone.share (0: none)
    double                    share_toast_at = -1; // the arrival of the share it shows
    uint32_t                  enf_beeps      = 0;  // nav.enf_beeps already toasted
    KeyFeedback               key_feedback;        // what a key of the key control did
    Library                   library;
    std::future<Library>      library_scan; // --music, on a worker thread
    Player                    player;
    MusicScreen               music;
    HudScreen                 hud;
    SessionLog                vehicle;      // RCN replay (--vehicle-log)
    FtavnFeed                 vehicle_live; // live RCN from ftavnd (--vehicle-socket)
    NoiseGain                 noise;        // the output level from speed / rpm
    Spectrum                  spectrum;     // of the music heard, behind the HUD and the music screen
    // song toasts stack, each with its album's cover: the last few albums' covers
    // ponytail: 4 slots round robin; a 5th album while 4 others are still shown takes the oldest's picture away
    struct ToastCover {
        int    album = -1;
        GLuint tex   = 0;
        bool   ok    = false;
    };
    const Track*              toast_track = nullptr; // the track last announced
    std::array<ToastCover, 4> toast_covers;
    size_t                    toast_cover_next = 0; // the slot taken next
    size_t                    toast_cover_slot = 0; // the slot toast_cover decodes into
    std::future<Cover>        toast_cover;
    // audio (without a device the main thread pulls it: Sound::pump)
    MusicStream           stream;
    int                   tokens = 0, cur_token = -1, follow_token = -1;
    int                   sent_serial = -1, follow_track = -2;
    float                 sent_gain = -1, follow_gain = -1;
    nlohmann::json        music_restore; // from settings.json, applied once the library is read
    PhoneApi              phone;
    coop::TaskHandle      http_events;
    coop::TaskHandle      persist_events;
    coop::TaskHandle      bt_events;
    std::optional<Screen> hu_mode; // HU screen from the phone; nullopt: auto
    // HU screen switch: the shown screen dips to dark, the new one comes up
    // out of it (one screen drawn per frame, plus one dark quad while it runs)
    std::optional<Screen> shown_screen; // nullopt: before the first frame
    Anim                  screen_dip = {0, 0.15f};
    // the key control's left / center right (K1 / K2 / K3): evdev codes from any keyboard, set from the phone;
    // gestures detected here
    static constexpr auto             default_key_codes = std::array<uint32_t, 3>{KEY_Z, KEY_X, KEY_C};
    static constexpr auto             key_learn_s       = 15.0; // the phone's wait for a key gives up after this
    std::array<uint32_t, 3>           key_codes         = default_key_codes;
    std::array<KeyGestureDetector, 3> key_gestures;
    std::optional<size_t>             key_learn;        // the next press goes to this button (no action)
    double                            key_learn_at = 0; // real_now
    // external keyboards (Display::on_keyboard): input devices read per group; a toast and a sound when
    // a group's first one comes or its last one goes (docs/keyboard-control.md "Connection")
    struct KeyboardGroup {
        int         devices = 0; // input devices read
        std::string name;        // the first one's (the toasts')
    };
    std::map<std::string, KeyboardGroup> keyboards;
    // a Bluetooth keyboard's connect toast waits for its battery level (Bt::start_battery), at most this long
    static constexpr auto kbd_battery_wait_s = 1.0;
    struct KeyboardToast {
        std::string group, name;
        double      at = 0; // real_now
    };
    std::optional<KeyboardToast> kbd_toast;

    bool running = true;

    // recording / script
    long                                        frame_no           = 0;
    double                                      up_time            = 0; // real seconds of frames, until start_background()
    bool                                        background_started = false;
    long                                        record_no          = 0;
    long                                        last_recorded      = -1;
    std::vector<std::pair<double, std::string>> script; // (sim time, key or API call)
    size_t                                      script_idx = 0;

    // stats (wall-clock, nanoseconds)
    uint64_t stat_wall0      = 0;
    uint64_t stat_max_ns     = 0;
    long     stat_frames     = 0;
    uint64_t stat_map_ns     = 0; // map->draw time (main + panel) summed over the window
    uint64_t stat_map_max_ns = 0;
    uint64_t stat_busy_ns    = 0; // frame processing time (without vsync / --fps cap waits) summed over the window

    // one-time setup. Returns false (and logs) on fatal error.
    auto init(const Options& opts) -> bool;
    // run the main loop; returns process exit code.
    auto run() -> int;
    auto start_background() -> void;
    auto deinit() -> void;

    auto create_display() -> bool;
    auto quit() -> void;
    // the screen on the HU: auto = nav while a route is searched / guided, else the HUD
    auto hu_screen() const -> Screen;
    auto hu_mode_name() const -> const char*; // auto / hud / nav / music
    auto screen_key(const std::string& key) -> bool;
    auto key_action(KeyButton button, KeyGesture gesture) -> void;
    auto key_notice(Screen where, std::string text, LineIcon icon, Color accent, bool sound_ = true, std::string sub = {}) -> void;
    auto update_share_toast() -> void;
    auto update_enf_toast() -> void;
    auto route_action() -> std::string; // the hold of the right key; what it did, for the log
    auto hud_key(const std::string& key) -> bool;
    auto signal_task() -> coop::Async<void>;
    auto main_loop() -> coop::Async<void>;
    auto frame(double real_dt) -> void;
    auto handle_key(const std::string& key) -> void;
    // a key from a keyboard (or a --script "code" line), press and release
    auto on_key(uint32_t code, bool pressed) -> void;
    auto on_keyboard(const std::string& group, const std::string& name, bool present) -> void;
    auto show_kbd_toast(const std::string& name, bool present, std::optional<int> battery) -> void;
    auto update_kbd_toast() -> void;
    // false: not three distinct codes
    auto set_key_codes(const std::array<uint32_t, 3>& codes) -> bool;
    auto learn_key(std::optional<size_t> button) -> void;
    auto music_key(const std::string& key) -> bool;
    auto update_music(double real_dt) -> void;
    auto sync_stream() -> void;
    // the player's state for settings.json, and back
    auto music_settings() const -> nlohmann::json;
    auto restore_music(const nlohmann::json& j) -> void;
    auto load_script(const std::string& path) -> void;
    auto run_script_entry(const std::string& cmd) -> void;
    auto dispatch_script(double sim_time) -> void;
    auto record_frame() -> void;
    auto update_stats(uint64_t frame_ns) -> void;
};
