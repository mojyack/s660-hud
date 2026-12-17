#include "app.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <random>
#include <sstream>

#include <coop/io.hpp>
#include <coop/promise.hpp>
#include <coop/runner.hpp>
#include <coop/timer.hpp>
#include <linux/input-event-codes.h>
#include <sys/signalfd.h>
#include <unistd.h>

#include "core/colors.hpp"
#include "core/idle-io.hpp"
#include "core/log.hpp"
#include "core/time.hpp"

namespace {
constexpr auto default_font = "/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc";
constexpr auto default_bold = "/usr/share/fonts/noto-cjk/NotoSansCJK-Bold.ttc";

auto exe_dir() -> std::string {
    auto       buf = std::array<char, 4096>();
    const auto n   = readlink("/proc/self/exe", buf.data(), buf.size() - 1);
    if(n <= 0) {
        return ".";
    }
    auto       path  = std::string(buf.data(), size_t(n));
    const auto slash = path.rfind('/');
    return slash == std::string::npos ? std::string(".") : path.substr(0, slash);
}

// --data: absolute, or relative to the cwd if it exists there, else relative
// to the executable's parent (so build-*/sidecar finds sidecar/data from anywhere)
auto resolve_data_dir(const std::string& dir) -> std::string {
    namespace fs = std::filesystem;
    if(dir.empty() || dir.front() == '/' || fs::is_directory(dir)) {
        return dir;
    }
    const auto alt = fs::path(exe_dir()) / ".." / dir;
    if(fs::is_directory(alt)) {
        return fs::weakly_canonical(alt).string();
    }
    return dir;
}

// linux input key code (KEY_*, US layout) -> the key names --script uses
auto key_name(const uint32_t code) -> std::string_view {
    static constexpr auto keys = std::to_array<std::pair<uint32_t, std::string_view>>({
        {KEY_H, "H"},
        {KEY_1, "1"},
        {KEY_2, "2"},
        {KEY_3, "3"},
        {KEY_4, "4"},
        {KEY_5, "5"},
        {KEY_6, "6"},
        {KEY_7, "7"},
        {KEY_8, "8"},
        {KEY_9, "9"},
        {KEY_T, "T"},
        {KEY_W, "W"},
        {KEY_I, "I"},
        {KEY_F, "F"},
        {KEY_P, "P"},
        {KEY_D, "D"},
        {KEY_S, "S"},
        {KEY_Q, "Q"},
        {KEY_F1, "F1"},
        {KEY_F2, "F2"},
        {KEY_F3, "F3"},
        {KEY_F4, "F4"},
        {KEY_N, "N"},
        {KEY_B, "B"},
        {KEY_K, "K"},
        {KEY_G, "G"},
        {KEY_U, "U"},
        {KEY_R, "R"},
        {KEY_V, "V"},
        {KEY_O, "O"},
        {KEY_ESC, "Esc"},
    });
    const auto            it   = std::ranges::find(keys, code, &std::pair<uint32_t, std::string_view>::first);
    return it != keys.end() ? it->second : "";
}
} // namespace

// Log why no display could be opened, in plain words: which output was tried
// and whether any DRM connector (HDMI) reports a display.
// (outside the anonymous namespace on purpose: cutil's LOG_* macros parse the
// function name at compile time, and "{anonymous}::" breaks that under ASan)
static auto explain_display_failure(const std::string_view kind) -> void {
    namespace fs   = std::filesystem;
    auto connected = std::string();
    auto ec        = std::error_code();
    for(const auto& e : fs::directory_iterator("/sys/class/drm", ec)) {
        auto in     = std::ifstream(e.path() / "status");
        auto status = std::string();
        if(in >> status && status == "connected") {
            connected += (connected.empty() ? "" : ", ") + e.path().filename().string();
        }
    }
    LOG_ERROR(logger, "no usable display ({}); connected DRM outputs: {}", kind, connected.empty() ? "none (is HDMI plugged in?)" : connected);
    LOG_ERROR(logger, "hint: without a compositor sidecar draws to the DRM output (--display kms) with HDMI connected (needs /dev/dri "
                      "and /dev/input access: 'video' / 'input' groups, and no other DRM master); inside sway it opens a window "
                      "(--display wayland); with no display at all use --display none");
}

auto App::init(const Options& o) -> bool {
    opts          = o;
    opts.data_dir = resolve_data_dir(opts.data_dir);
    LOG_INFO(logger, "data dir: {}", opts.data_dir);
    if(!opts.record_dir.empty()) {
        auto ec = std::error_code();
        std::filesystem::create_directories(opts.record_dir, ec); // --record DIR may not exist yet
    }

    // on a cold boot the GL driver (create_display) waits ~2.5 s on the SD
    // card: open the fonts and the audio device meanwhile
    const auto reg   = opts.font.empty() ? default_font : opts.font.c_str();
    const auto bold  = opts.font.empty() ? default_bold : opts.font.c_str();
    auto       early = std::async(std::launch::async, [&] {
        sound.init(!opts.headless);
        return text.open(reg, bold, hud_font);
    });
    if(!create_display()) {
        return false;
    }
    renderer = std::make_unique<Renderer>();
    ensure(renderer->init(canvas_w, canvas_h));
    ensure(early.get() && text.init_gl(*renderer), "font init failed (regular={}, bold={})", reg, bold);

    sound.music  = [this](float* const out, const int frames, const uint64_t at) { stream.fill(out, frames, at); };
    sound.master = noise.update(0); // at rest: the headroom below full scale
    sound.start();
    if(!opts.headless) {
        player.rng.seed(std::random_device()()); // headless keeps the fixed seed (reproducible)
    }

    if(opts.speed != 1) {
        LOG_INFO(logger, "initial speed x{}", clock.set_speed(opts.speed));
    }
    if(opts.headless && opts.max_sim_time <= 0) {
        opts.max_sim_time = 60;
        LOG_WARN(logger, "--display none without --max-sim-time: capping at {}s", opts.max_sim_time);
    }
    if(!nav.init(opts, clock, *renderer, text, sound)) {
        return false;
    }
    nav.toasts = &toasts;
    music.init(player, *renderer, text);
    hud.init(*renderer, text);
    spectrum.init();
    music.spectrum = &spectrum;
    hud.spectrum   = &spectrum;
    if(!opts.vehicle_log.empty()) {
        vehicle.open_replay(opts.vehicle_log);
    } else if(!opts.vehicle_socket.empty()) {
        vehicle_live.open(opts.vehicle_socket);
        hud.live = true;
    }
    if(!opts.music_dir.empty()) {
        music.empty_msg = "曲を読み込んでいます…";
    } else {
        music.empty_msg  = "音楽のフォルダがありません";
        music.empty_hint = "起動オプション --music で指定してください";
    }
    music.empty_t.reset(music.empty_msg); // the first message is there at once
    music.empty_h.reset(music.empty_hint);
    if(!opts.script.empty()) {
        load_script(opts.script);
    }
    {
        // the API is always there (--script calls it); --http-port 0 only
        // turns the server off. A run that spells out its scenario (demo /
        // verification) must be reproducible and must not overwrite the
        // saved state, and neither does a run without the server.
        const auto www     = !opts.www_dir.empty() ? opts.www_dir : (std::filesystem::path(exe_dir()) / ".." / ".." / "ui" / "phone").lexically_normal().string();
        const auto persist = opts.http_port > 0 && opts.script.empty() && opts.record_dir.empty();
        if(!phone.init(*this, uint16_t(opts.http_port), www, opts.data_dir, persist)) {
            LOG_WARN(logger, "phone: http server not started, continuing without the web ui");
        }
    }

    if(opts.headless) {
        start_background(); // reproducible runs: everything from the first frame
    }
    if(opts.headless && library_scan.valid()) {
        update_music(0); // reproducible runs: playing from the first frame
    }

    LOG_INFO(logger, "init done: display={} {}x{}, canvas {}x{} ({})", display_mode_names[size_t(opts.display)], display->width, display->height,
             canvas_w, canvas_h, stretch ? "stretched" : "aspect fit");
    return true;
}

// --display none -> offscreen, wayland -> a window, kms -> straight to the DRM output (the HU)
auto App::create_display() -> bool {
    if(opts.display == DisplayMode::none) {
        display = open_headless_display(canvas_w, canvas_h);
    } else if(opts.display == DisplayMode::wayland) {
        display = open_wayland_display(canvas_w * 2, canvas_h * 2);
    } else {
        display = open_kms_display();
    }
    if(display == nullptr) {
        explain_display_failure(display_mode_names[size_t(opts.display)]);
        return false;
    }
    // KMS: 480x272 -> the whole output (the HU's 720x480, which it maps back
    // onto its 480x272 panel); a window keeps an integer scale
    stretch              = opts.display != DisplayMode::wayland;
    display->on_key      = [this](const uint32_t code, const bool pressed) { on_key(code, pressed); };
    display->on_close    = [this] { quit(); };
    display->on_keyboard = [this](const std::string& group, const std::string& name, const bool present) { on_keyboard(group, name, present); };
    return true;
}

auto App::on_keyboard(const std::string& group, const std::string& name, const bool present) -> void {
    if(!present && !keyboards.contains(group)) {
        return;
    }
    auto& g = keyboards[group];
    g.devices += present ? 1 : -1;
    if(g.devices != (present ? 1 : 0)) {
        return; // another input device of the same keyboard
    }
    if(present) {
        g.name = name;
    }
    const auto label = g.name;
    if(!present) {
        keyboards.erase(group);
    }
    LOG_INFO(logger, "keyboard {} ({}): {}", label, group, present ? "connected" : "disconnected");
    if(kbd_toast && kbd_toast->group == group) {
        kbd_toast.reset(); // gone before its battery level came: only the disconnect
    }
    // a Bluetooth device (the group is its address) may tell its battery level
    const auto bt_addr = group.size() == 17 && group[2] == ':' && group[14] == ':';
    if(present && bt_addr && phone.bt.start_battery(group)) {
        if(kbd_toast) {
            show_kbd_toast(kbd_toast->name, true, std::nullopt); // another one's query was cut
        }
        kbd_toast = KeyboardToast{group, label, real_now};
        return;
    }
    show_kbd_toast(label, present, std::nullopt);
}

// "キー操作 有効" / "キー操作 無効" (the phone's キー操作), the device and its battery level below
auto App::show_kbd_toast(const std::string& name, const bool present, const std::optional<int> battery) -> void {
    // a long name is cut, the level stays
    const auto level = battery ? std::format(" {}%", *battery) : std::string();
    const auto title = std::string(present ? "キー操作 有効" : "キー操作 無効");
    auto       sub   = text.fit(FontSize::xs, name, Toasts::text_w - text.width(FontSize::xs, level)) + level;
    LOG_INFO(logger, "keyboard toast: {} / {}", title, sub);
    toasts.show(Toast{.title    = title,
                      .sub      = std::move(sub),
                      .icon     = LineIcon::keyboard,
                      .accent   = present ? colors::txt : colors::sub,
                      .duration = 4,
                      .slashed  = !present});
    sound.play(present ? Se::kbd_on : Se::kbd_off, clock.sim_time);
}

// the connect toast waiting for the battery level: when the query ends, or after kbd_battery_wait_s without it
auto App::update_kbd_toast() -> void {
    if(!kbd_toast) {
        return;
    }
    const auto& b = phone.bt.battery;
    if(b.addr == kbd_toast->group && !phone.bt.battery_done() && real_now - kbd_toast->at < kbd_battery_wait_s) {
        return;
    }
    show_kbd_toast(kbd_toast->name, true, b.addr == kbd_toast->group ? b.percent : std::nullopt);
    kbd_toast.reset();
}

auto App::on_key(const uint32_t code, const bool pressed) -> void {
    if(key_learn && pressed && code != 0) {
        auto codes = key_codes;
        // the key of another button: the two swap
        if(const auto it = std::ranges::find(codes, code); it != codes.end()) {
            *it = codes[*key_learn];
        }
        codes[*key_learn] = code;
        LOG_INFO(logger, "key K{} = {}", *key_learn + 1, code);
        set_key_codes(codes);
        key_learn = std::nullopt;
        sound.play(Se::key_done, clock.sim_time);
        return;
    }
    if(const auto it = std::ranges::find(key_codes, code); it != key_codes.end()) {
        const auto b   = KeyButton(it - key_codes.begin());
        auto&      d   = key_gestures[size_t(b)];
        const auto now = ticks_ns() * 1e-9;
        if(!pressed) {
            d.release(now);
            key_feedback.key_release(b);
        } else {
            key_feedback.key_press(b);
            if(const auto g = d.press(now)) {
                key_feedback.key_gesture(b, *g);
                key_action(b, *g);
            }
        }
    } else if(const auto name = key_name(code); pressed && !name.empty()) {
        handle_key(std::string(name));
    }
}

auto App::set_key_codes(const std::array<uint32_t, 3>& codes) -> bool {
    const auto ok = [](const uint32_t c) { return c > 0 && c <= KEY_MAX; };
    ensure(std::ranges::all_of(codes, ok) && codes[0] != codes[1] && codes[1] != codes[2] && codes[0] != codes[2]);
    if(codes != key_codes) {
        key_codes    = codes;
        key_gestures = {}; // a key held across the change would be stuck
    }
    return true;
}

auto App::learn_key(const std::optional<size_t> button) -> void {
    if(button != key_learn) {
        LOG_INFO(logger, "key learn: {}", button ? std::format("K{}", *button + 1) : "off");
    }
    key_learn    = button;
    key_learn_at = real_now;
}

auto App::hu_screen() const -> Screen {
    if(hu_mode) {
        return *hu_mode;
    }
    const auto r = nav.route_state();
    return r == RouteState::guiding || r == RouteState::searching || r == RouteState::positioning ? Screen::nav : Screen::hud;
}

auto App::hu_mode_name() const -> const char* {
    return hu_mode ? screen_names[size_t(*hu_mode)] : hu_auto_name;
}

auto App::quit() -> void {
    running = false;
    display->presented.notify(); // the render loop may be waiting for a frame
}

// SIGINT / SIGTERM (blocked in every thread by main) arrive on a signalfd
auto App::signal_task() -> coop::Async<void> {
    const auto mask = quit_signals();
    signal_fd       = signalfd(-1, &mask, SFD_NONBLOCK | SFD_CLOEXEC);
    if(signal_fd.as_handle() < 0) {
        LOG_WARN(logger, "signalfd: {}", strerror(errno));
        co_return;
    }
    co_await coop::wait_for_file(signal_fd.as_handle(), true, false);
    LOG_INFO(logger, "signal: quitting");
    quit();
}

// one entry per line, '#' to the end of the line is a comment:
//   <sim_sec> <key>                      a key press (handle_key)
//   <sim_sec> code <N>                   a press and release of the evdev code N (on_key)
//   <sim_sec> kbd add|remove GROUP NAME  an external keyboard's input device came / went (on_keyboard)
//   <sim_sec> <METHOD> <path> [json]     a phone API call (GET / POST / PUT / DELETE)
// entries at the same time run in file order
auto App::load_script(const std::string& path) -> void {
    auto in = std::ifstream(path);
    if(!in) {
        LOG_WARN(logger, "cannot open script {}", path);
        return;
    }
    auto line = std::string();
    while(std::getline(in, line)) {
        if(const auto hash = line.find('#'); hash != std::string::npos) {
            line.erase(hash);
        }
        auto ss  = std::istringstream(line);
        auto t   = 0.0;
        auto cmd = std::string();
        if(ss >> t >> std::ws && std::getline(ss, cmd)) {
            while(!cmd.empty() && std::isspace(static_cast<unsigned char>(cmd.back()))) {
                cmd.pop_back();
            }
            script.emplace_back(t, cmd);
        }
    }
    std::ranges::stable_sort(script, {}, &std::pair<double, std::string>::first);
    LOG_INFO(logger, "script {}: {} entries", path, script.size());
}

auto App::run_script_entry(const std::string& cmd) -> void {
    auto ss     = std::istringstream(cmd);
    auto method = std::string();
    ss >> method;
    if(method == "code") {
        // "code N": a press and release of the evdev code N, as from a keyboard (the gestures run on real time)
        auto code = uint32_t(0);
        ss >> code;
        on_key(code, true);
        on_key(code, false);
        return;
    }
    if(method == "kbd") {
        // "kbd add GROUP NAME" / "kbd remove GROUP NAME": an input device of an external keyboard (on_keyboard)
        auto op = std::string(), group = std::string(), name = std::string();
        ss >> op >> group >> std::ws;
        std::getline(ss, name);
        on_keyboard(group, name, op == "add");
        return;
    }
    if(method != "GET" && method != "POST" && method != "PUT" && method != "DELETE") {
        handle_key(cmd);
        return;
    }
    auto req = HttpRequest{.method = method};
    ss >> req.path >> std::ws;
    std::getline(ss, req.body);
    if(const auto q = req.path.find('?'); q != std::string::npos) {
        req.query = req.path.substr(q + 1);
        req.path.erase(q);
    }
    const auto res = phone.handle(req);
    if(res.status != 200) {
        LOG_WARN(logger, "script: {} {}: {} {}", req.method, req.path, res.status, res.body);
    }
}

auto App::dispatch_script(const double sim_time) -> void {
    while(script_idx < script.size() && script[script_idx].first <= sim_time) {
        LOG_INFO(logger, "script @ t={:.2f}: {}", script[script_idx].first, script[script_idx].second);
        run_script_entry(script[script_idx].second);
        script_idx += 1;
    }
}

auto App::handle_key(const std::string& key) -> void {
    if(key == "F") {
        LOG_INFO(logger, "key F: fast-forward x{}", clock.cycle_speed());
    } else if(key == "P") {
        LOG_INFO(logger, "key P: {}", clock.toggle_pause() ? "paused" : "resumed");
    } else if(key == "Q" || key == "Esc") {
        running = false;
        LOG_INFO(logger, "key {}: quit", key);
    } else if(key.size() == 1 && key[0] >= '1' && key[0] <= '9') {
        // the key control's codes: 1-3 left, 4-6 center, 7-9 right; tap / double tap / hold each
        const auto i = key[0] - '1';
        key_action(KeyButton(i / 3), KeyGesture(i % 3));
    } else if(!screen_key(key) && !music_key(key) && !hud_key(key) && !nav.handle_key(key)) {
        LOG_WARN(logger, "unknown key '{}'", key);
    }
}

// the key control table (docs/keyboard-control.md), on the screen shown
auto App::key_action(const KeyButton button, const KeyGesture gesture) -> void {
    constexpr auto buttons  = std::array{"left", "center", "right"};
    constexpr auto gestures = std::array{"tap", "double", "hold"};
    const auto     screen   = hu_screen();
    using I                 = LineIcon;
    // what the HU shows and plays for it (docs/keyboard-control.md "Feedback")
    const auto done = [&] { sound.play(Se::key_done, clock.sim_time); };
    const auto noop = [&](std::string text) {
        key_feedback.pill(std::move(text), I::alert, colors::orange);
        sound.play(Se::key_noop, clock.sim_time);
    };
    const auto jump = [&](const std::optional<Screen> mode) {
        const auto was_auto = !hu_mode;
        hu_mode             = mode;
        if(mode) {
            done(); // the screen dips: no more is needed
        } else if(was_auto) {
            noop("すでに自動切替");
        } else {
            if(hu_screen() == screen) {
                key_feedback.pill("自動切替", I::check, colors::green);
            }
            done();
        }
        return std::format("hu={}", hu_mode_name());
    };
    const auto zoom = [&](const int d) {
        const auto old = std::exchange(nav.zoom_step, std::clamp(nav.zoom_step + d, -2, 2));
        key_feedback.zoom(nav.zoom_step, old == nav.zoom_step);
        sound.play(old == nav.zoom_step ? Se::key_noop : Se::key_done, clock.sim_time);
        return std::format("zoom={}", nav.zoom_step);
    };
    const auto volume = [&](const int d) {
        const auto old = std::exchange(player.level, std::clamp(player.level + d, 0, 100));
        key_feedback.volume(player.level, old == player.level);
        if(old == player.level) {
            sound.play(Se::key_noop, clock.sim_time); // a change is heard in the music itself
        }
        return std::format("level={}", player.level);
    };
    const auto skip = [&](const bool next) {
        next ? player.next() : player.prev();
        if(player.track() == nullptr) { // else the track toast / the music screen shows it
            key_notice(Screen::music, "曲がありません", I::alert, colors::orange);
        }
        return std::format("{} track: {}", next ? "next" : "prev", player.track() != nullptr ? player.track()->title : "none");
    };
    auto result = std::string();
    switch(gesture) {
    case KeyGesture::tap:
        switch(button) {
        case KeyButton::left:
            result = jump(screen == Screen::hud ? Screen::nav : Screen::hud);
            break;
        case KeyButton::center:
            result = screen == Screen::nav ? zoom(1) : volume(10);
            break;
        case KeyButton::right:
            result = screen == Screen::nav ? zoom(-1) : volume(-10);
            break;
        }
        break;
    case KeyGesture::double_tap:
        switch(button) {
        case KeyButton::left:
            result = jump(screen == Screen::music ? Screen::nav : Screen::music);
            break;
        case KeyButton::center:
            result = skip(true);
            break;
        case KeyButton::right:
            result = skip(false);
            break;
        }
        break;
    case KeyGesture::hold:
        switch(button) {
        case KeyButton::left:
            result = jump(std::nullopt);
            break;
        case KeyButton::center:
            player.paused = !player.paused;
            if(player.track() == nullptr) {
                key_notice(Screen::music, "曲がありません", I::alert, colors::orange);
            } else if(shown_screen != Screen::music) { // the music screen shows it on the cover; no sound: the music itself is heard
                key_notice(Screen::music, player.paused ? "一時停止" : "再生", player.paused ? I::pause : I::play, colors::cyan, false);
            }
            result = std::format("paused={}", player.paused);
            break;
        case KeyButton::right:
            result = route_action();
            break;
        }
        break;
    }
    LOG_INFO(logger, "key {} {} on {}: {}", buttons[size_t(button)], gestures[size_t(gesture)], screen_names[size_t(screen)], result);
}

// with a destination: cancel; else guide to the waiting share, else to the first saved place
auto App::route_action() -> std::string {
    using I = LineIcon;
    if(nav.have_dest) {
        key_notice(Screen::nav, "案内を中止", I::xmark, colors::orange);
        nav.cancel_route();
        return "route cancelled";
    }
    const auto guide = [&](const LatLon& ll, const std::string& name, const std::string& addr) {
        phone.guide_to(ll, name, addr);
        key_notice(Screen::nav, "案内開始", I::location, colors::cyan, true, name);
    };
    if(const auto s = std::exchange(phone.share, std::nullopt)) {
        guide(s->ll, s->name, s->addr);
        return std::format("guide to the share '{}'", s->name);
    }
    if(!phone.places.empty()) {
        const auto& p = phone.places.front();
        guide(p.ll, p.name, p.addr);
        return std::format("guide to the place '{}'", p.name);
    }
    key_notice(Screen::nav, "案内先がありません", I::alert, colors::orange);
    return "nothing: no share, no saved place";
}

// a key's result that belongs to `where`: there the pill ("text: sub"),
// elsewhere a toast (sub: its second line, none: one line); the done / no-op sound unless !sound_
auto App::key_notice(const Screen where, std::string text, const LineIcon icon, const Color accent, const bool sound_, std::string sub) -> void {
    if(sound_) {
        sound.play(icon == LineIcon::alert ? Se::key_noop : Se::key_done, clock.sim_time);
    }
    if(shown_screen == where) {
        key_feedback.pill(sub.empty() ? std::move(text) : text + ": " + sub, icon, accent);
    } else {
        toasts.show(Toast{.title = std::move(text), .sub = std::move(sub), .icon = icon, .accent = accent, .duration = 3});
    }
}

// HU screen keys: the phone's screen buttons (auto / hud / nav / music)
auto App::screen_key(const std::string& key) -> bool {
    constexpr auto keys  = std::array{"F1", "F2", "F3", "F4"};
    constexpr auto modes = std::array<std::optional<Screen>, 4>{std::nullopt, Screen::hud, Screen::nav, Screen::music};
    for(auto i = 0uz; i < keys.size(); i += 1) {
        if(key == keys[i]) {
            hu_mode = modes[i];
            LOG_INFO(logger, "key {}: hu={}", key, hu_mode_name());
            return true;
        }
    }
    return false;
}

// HUD keys: stand-ins for the car (testing without it)
auto App::hud_key(const std::string& key) -> bool {
    if(key == "V") {
        hud.select_flip = !hud.select_flip;
        LOG_INFO(logger, "key V: Select inverted={}", hud.select_flip);
    } else if(key == "O") {
        hud.start_opening();
        LOG_INFO(logger, "key O: HUD opening");
    } else {
        return false;
    }
    return true;
}

// music keys: stand-ins for the phone's music controls (docs/phone-ui.md)
auto App::music_key(const std::string& key) -> bool {
    using R = Player::Range;
    if(key == "N") {
        player.next();
    } else if(key == "B") {
        player.prev();
    } else if(key == "K") {
        player.paused = !player.paused;
    } else if(key == "G") {
        player.set_range(R((int(player.range) + 1) % 3));
    } else if(key == "U") { // off -> album -> ... -> the range -> off
        player.set_shuffle(!player.shuffle ? std::optional(R::album) : *player.shuffle >= player.range ? std::nullopt
                                                                                                       : std::optional(R(int(*player.shuffle) + 1)));
    } else if(key == "R") {
        player.repeat = Player::Repeat((int(player.repeat) + 1) % 3);
    } else {
        return false;
    }
    LOG_INFO(logger, "key {}: music range={} shuffle={} repeat={} paused={}", key, int(player.range),
             player.shuffle ? int(*player.shuffle) : -1, int(player.repeat), player.paused);
    return true;
}

// the library scan, the player, the music screen; a toast for a new track on the other screens
auto App::update_music(const double real_dt) -> void {
    if(library_scan.valid() && (opts.headless || library_scan.wait_for(std::chrono::seconds(0)) == std::future_status::ready)) {
        library = library_scan.get();
        player.start(library);
        if(library.tracks.empty()) {
            music.empty_msg  = "曲がありません";
            music.empty_hint = text.fit(FontSize::xs, ".ogg がありません: " + opts.music_dir, 440);
        }
        if(!music_restore.is_null()) {
            restore_music(music_restore);
        }
        toast_track = player.track(); // the first track is not news
    }
    sync_stream();
    if(sound.device == nullptr) {
        sound.pump(real_dt);
    }
    hud.spectrum_layer.update(real_dt);
    music.spectrum_layer.update(real_dt);
    if(hud.spectrum_layer.visible() || music.spectrum_layer.visible()) {
        // as heard: ReplayGain stays, the music level is taken out (0: nothing heard, nothing shown)
        const auto v = player.level / 100.f;
        spectrum.update(sound.tap, sound.heard, v > 0 ? 1 / (v * v) : 0.f, real_dt);
    } else {
        spectrum.reset();
    }
    music.update(real_dt, shown_screen == Screen::music);
    if(const auto* const t = player.track(); t != toast_track) {
        toast_track = t;
        if(t != nullptr && shown_screen != Screen::music) {
            toasts.show(Toast{.title = t->title, .sub = library.byline(*t), .icon = LineIcon::note, .accent = colors::cyan, .key = t->album});
        }
    }
    // the track toast's cover: decoded off the main thread per album, shown (faded in) once it is there.
    // One decode at a time (replacing a running std::async future would block until it ends)
    if(toast_cover.valid() && toast_cover.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        const auto c  = toast_cover.get();
        auto&      tc = toast_covers[toast_cover_slot];
        if(c.ok) {
            Renderer::upload(tc.tex, Cover::art_size, Cover::art_size, c.art.data());
        }
        tc.ok = c.ok;
    }
    const auto slot_of = [this](const int album) { return std::ranges::find(toast_covers, album, &ToastCover::album); };
    for(const auto& i : toasts.items) {
        if(i.toast.icon != LineIcon::note || i.toast.key < 0) {
            continue;
        }
        if(const auto s = slot_of(i.toast.key); s != toast_covers.end()) {
            toasts.set_image(i.id, s->ok ? s->tex : 0);
        } else if(!toast_cover.valid()) {
            toast_cover_slot = std::exchange(toast_cover_next, (toast_cover_next + 1) % toast_covers.size());
            auto& tc         = toast_covers[toast_cover_slot];
            tc.album         = i.toast.key;
            tc.ok            = false;
            toast_cover      = std::async(std::launch::async, load_cover, library.albums[size_t(tc.album)].dir);
        }
    }
}

// the player <-> the audio: the stream plays what the player says, the player
// takes the heard position, gapless track changes and track ends from it
auto App::sync_stream() -> void {
    if(player.track() == nullptr) {
        return;
    }
    const auto index = [&](const Track& t) { return int(&t - library.tracks.data()); };
    const auto h     = stream.heard(sound.heard);
    if(player.serial != sent_serial) {
        // a jump (phone / keys) not sent yet: what is heard belongs to the old track
    } else if(h.token >= 0 && h.token == follow_token) {
        player.advance();
        cur_token    = std::exchange(follow_token, -1);
        follow_track = -2;
        // the follower changed after the stream had started it: jump to the right one
        sent_serial = h.track == index(*player.track()) ? player.serial : -1;
    } else if(h.token >= 0 && h.token == cur_token) {
        if(h.ended) {
            player.finish();
        } else {
            player.pos = std::min(h.pos, player.track()->duration);
        }
    }
    const auto& t    = *player.track();
    const auto  gain = player.gain(t);
    if(player.serial != sent_serial) {
        sent_serial  = player.serial;
        cur_token    = ++tokens;
        sent_gain    = gain;
        follow_track = -2;
        stream.play({cur_token, index(t), t.path, player.pos, gain});
    } else if(gain != sent_gain) {
        sent_gain = gain;
        stream.set_gain(gain);
    }
    stream.set_paused(player.paused);
    const auto f  = player.follower();
    const auto ft = f ? player.queue[size_t(*f)] : -1;
    const auto fg = ft >= 0 ? player.gain(library.tracks[size_t(ft)]) : 0.f;
    if(ft != follow_track || fg != follow_gain) {
        follow_track = ft;
        follow_gain  = fg;
        follow_token = ++tokens;
        stream.follow({follow_token, ft, ft >= 0 ? library.tracks[size_t(ft)].path : "", 0, fg});
    }
}

namespace {
constexpr auto range_names  = std::array{"album", "artist", "all"};
constexpr auto repeat_names = std::array{"none", "one", "all"};
} // namespace

auto App::music_settings() const -> nlohmann::json {
    if(library_scan.valid()) {
        return music_restore; // not read yet: keep what was saved
    }
    const auto* const t = player.track();
    return {
        {"path", t != nullptr ? t->path : ""},
        {"pos", int(player.pos) / 10 * 10}, // ponytail: 10 s steps, so a playing track rewrites settings.json every 10 s, not every second
        {"paused", player.paused},
        {"range", range_names[size_t(player.range)]},
        {"shuffle", player.shuffle ? range_names[size_t(*player.shuffle)] : "off"},
        {"repeat", repeat_names[size_t(player.repeat)]},
        {"level", player.level},
    };
}

// {range, shuffle, repeat, level} (PUT /music) and, from settings.json, {path, pos, paused}
auto App::restore_music(const nlohmann::json& j) -> void {
    const auto pick = [&](const char* const key, const auto& names) -> int {
        return j.contains(key) && j[key].is_string() ? name_index(names, j[key].get_ref<const std::string&>()) : -1;
    };
    if(j.contains("path") && j["path"].is_string()) {
        const auto it = std::ranges::find(library.tracks, j["path"].get<std::string>(), &Track::path);
        if(it != library.tracks.end()) {
            player.play_track(int(it - library.tracks.begin()));
            player.pos    = j.value("pos", 0.0);
            player.paused = j.value("paused", false);
        }
    }
    if(const auto r = pick("range", range_names); r >= 0) {
        player.set_range(Player::Range(r));
    }
    if(const auto s = pick("shuffle", range_names); s >= 0) {
        player.set_shuffle(Player::Range(s));
    } else if(j.value("shuffle", "") == "off") {
        player.set_shuffle(std::nullopt);
    }
    if(const auto r = pick("repeat", repeat_names); r >= 0) {
        player.repeat = Player::Repeat(r);
    }
    if(j.contains("level") && j["level"].is_number()) {
        player.level = std::clamp(j["level"].get<int>(), 0, 100);
    }
}

auto App::record_frame() -> void {
    auto name = std::array<char, 64>();
    std::snprintf(name.data(), name.size(), "/frame-%06ld.png", record_no);
    renderer->save_png(opts.record_dir + name.data());
    record_no += 1;
    last_recorded = frame_no;
}

// Reads that the first screen does not need: the font files into the page
// cache, the router module, the music library. On a cold boot the SD card is the
// bottleneck, and these delayed the page faults and glyph reads of the first
// screen's opening animation by seconds, so they start once it has settled.
// ponytail: a fixed 2.5 s (the HUD opening is 1.7 s); wait for the screen's
// animations instead if a first screen ever animates longer.
auto App::start_background() -> void {
    background_started = true;
    text.prefetch();
    nav.preload_router();
    if(!opts.music_dir.empty()) {
        library_scan = std::async(std::launch::async, [dir = opts.music_dir, cache = opts.data_dir + "/music-cache.json"] {
            idle_io();
            return scan_library(dir, cache);
        });
    }
}

// an enforcement warning sounded (docs/enforcement.md): off the nav screen a
// toast with the point's kind, distance and limit (the nav shows its tile)
auto App::update_enf_toast() -> void {
    if(std::exchange(enf_beeps, nav.enf_beeps) == nav.enf_beeps || shown_screen == Screen::nav) {
        return;
    }
    const auto& e = nav.ui_state.enf;
    toasts.show(Toast{.title  = std::format("{} {} 先", enf_name(e.kind), fmt_distance(e.dist_m)),
                      .sub    = e.limit_kmh > 0 ? std::format("制限 {} km/h", e.limit_kmh) : "",
                      .icon   = LineIcon::camera,
                      .accent = enf_color(e.kind)});
}

// the waiting share (docs/keyboard-control.md): a toast for its 60 s, from its
// arrival; a new share ends the old one's toast, as its use does. Its gauge
// empties at the expiry, then the toast goes by itself (empty_s + out_s later)
auto App::update_share_toast() -> void {
    const auto expired = share_toast_at >= 0 && real_now - share_toast_at >= PhoneApi::share_s - 1e-3;
    const auto at      = phone.share ? phone.share->at : -1.0;
    if(at == share_toast_at) {
        return;
    }
    share_toast_at = at;
    if(const auto id = std::exchange(share_toast, 0); !expired) {
        toasts.dismiss(id);
    }
    if(phone.share) {
        share_toast = toasts.show(Toast{.title = "地点が共有されました", .sub = phone.share->name, .icon = LineIcon::pin, .accent = colors::cyan, .duration = PhoneApi::share_s + Toasts::empty_s + Toasts::out_s});
        sound.play(Se::share, clock.sim_time);
    }
}

// one frame: script keys, the screen's update and drawing, then recording
auto App::frame(const double real_dt) -> void {
    if(!background_started && (up_time += real_dt) > 2.5) {
        start_background();
    }
    real_now += real_dt;
    phone.expire_share();
    phone.bt.update();
    update_kbd_toast();
    if(key_learn && real_now - key_learn_at > key_learn_s) {
        learn_key(std::nullopt);
    }
    dispatch_script(clock.sched_time); // schedule time, so a scripted resume is never stranded
    // the key control's gestures in real time: fast-forward / pause don't change them
    const auto key_now = ticks_ns() * 1e-9;
    for(auto i = 0uz; i < key_gestures.size(); i += 1) {
        if(const auto g = key_gestures[i].update(key_now)) {
            key_feedback.key_gesture(KeyButton(i), *g);
            key_action(KeyButton(i), *g);
        }
    }
    nav.guide_toasts = shown_screen != Screen::nav;
    nav.update(real_dt);
    update_enf_toast();
    update_music(real_dt);
    const auto push_rcn = [this](const Rcn& r) {
        if(r.yaw_rate && (r.speed_meter || r.speed)) {
            // speed_meter can read 2-3 km/h at rest; the wheels read 0 then (PoseEkf)
            const auto still = r.wheel_speed_fr == 0 && r.wheel_speed_fl == 0 && r.wheel_speed_rr == 0 && r.wheel_speed_rl == 0;
            nav.push_rcn(*r.yaw_rate, still ? 0.0 : r.speed_meter ? *r.speed_meter
                                                                  : *r.speed);
        }
    };
    vehicle.poll(clock.sim_time, [&](const Rcn& r, const double t) { hud.push(r, t); push_rcn(r); noise.push(r); });
    vehicle_live.poll([&](const Rcn& r) { hud.push(r, clock.sim_time); push_rcn(r); noise.push(r); });
    sound.master = noise.update(real_dt);
    renderer->begin_frame(display->width, display->height, stretch || display->scaled);
    if(const auto want = hu_screen(); !shown_screen) {
        shown_screen = want;
    } else if(shown_screen != want) {
        if(screen_dip.step(true, real_dt) >= 1) {
            shown_screen = want; // at the darkest point
        }
    } else {
        screen_dip.step(false, real_dt);
    }
    hud.update(real_dt, clock.sim_time, shown_screen == Screen::hud && screen_dip.t == 0);
    if(shown_screen == Screen::nav) {
        nav.render();
    } else if(shown_screen == Screen::music) {
        music.render();
    } else {
        hud.render();
    }
    if(screen_dip.t > 0) {
        renderer->fill_rect(0, 0, canvas_w, canvas_h, with_a(colors::bg1, screen_dip.value()));
    }
    update_share_toast();
    toasts.now += real_dt;
    toasts.draw(*renderer, text);
    key_feedback.update(real_dt);
    key_feedback.draw(*renderer, text);
    stat_map_ns += nav.prof_map_ns;
    stat_map_max_ns = std::max(stat_map_max_ns, nav.prof_map_ns);

    if(!opts.record_dir.empty() && opts.record_every > 0 && (frame_no % opts.record_every) == 0) {
        record_frame();
    }
    frame_no += 1;
}

auto App::update_stats(const uint64_t frame_ns) -> void {
    if(!opts.stats) {
        return;
    }
    const auto now = ticks_ns();
    if(stat_wall0 == 0) {
        stat_wall0 = now;
    }
    stat_frames += 1;
    stat_busy_ns += frame_ns;
    stat_max_ns        = std::max(stat_max_ns, frame_ns);
    const auto elapsed = now - stat_wall0;
    if(elapsed >= 1'000'000'000ull) {
        const auto fps = stat_frames * 1e9 / double(elapsed);
        const auto avg = double(elapsed) / stat_frames / 1e6;
        LOG_INFO(logger, "stats: {:.1f} fps, avg {:.2f} ms, max {:.2f} ms; map draw avg {:.2f} ms, max {:.2f} ms; busy avg {:.2f} ms (sim t={:.1f})",
                 fps, avg, stat_max_ns / 1e6, stat_map_ns / 1e6 / stat_frames, stat_map_max_ns / 1e6, stat_busy_ns / 1e6 / stat_frames, clock.sim_time);
        stat_wall0      = now;
        stat_frames     = 0;
        stat_max_ns     = 0;
        stat_busy_ns    = 0;
        stat_map_ns     = 0;
        stat_map_max_ns = 0;
    }
}

auto App::run() -> int {
    auto runner = coop::Runner();
    runner.push_task(display->event_task(), &display_events);
    runner.push_task(signal_task(), &signal_events);
    runner.push_task(nav.router_task());
    if(phone.http.listen_fd.as_handle() >= 0) {
        runner.push_task(phone.http.task(), &http_events);
    }
    runner.push_task(phone.persist_task(), &persist_events);
    runner.push_task(phone.bt.task(), &bt_events);
    runner.push_task(main_loop());
    const auto ok = runner.run();
    if(!ok) {
        LOG_ERROR(logger, "coop runner deadlocked");
    }
    // always keep the final frame in a recording (e.g. the arrival screen)
    if(!opts.record_dir.empty() && frame_no > 0 && last_recorded != frame_no - 1) {
        record_frame();
    }
    LOG_INFO(logger, "run finished at sim t={:.2f}, {} frames", clock.sim_time, frame_no);
    return ok ? 0 : 1;
}

// One frame per iteration. On a screen, swap() returns at once and the loop
// waits for `presented` (page flip / frame callback), so the output's refresh
// paces it without blocking the runner. Headless: no display, runs as fast as
// possible (or at NAV_FPS_CAP for measurements).
auto App::main_loop() -> coop::Async<void> {
    if(opts.headless) {
        LOG_INFO(logger, "headless run: fps={}, max_sim_time={}s", opts.fps, opts.max_sim_time);
        // NAV_FPS_CAP=<n>: pace the headless loop to n frames per wall second,
        // like vsync on a display (performance measurements at real time;
        // unthrottled, the GPU queue runs far ahead and stalls unlike on the HU)
        auto cap_ns = uint64_t(0);
        if(const auto* const e = std::getenv("NAV_FPS_CAP"); e != nullptr && std::atof(e) > 0) {
            cap_ns = uint64_t(1e9 / std::atof(e));
            LOG_INFO(logger, "headless: capped at {} fps", std::atof(e));
        }
        auto next_frame = ticks_ns();
        while(running) {
            const auto t0 = ticks_ns();
            // a search runs on the router thread for a variable wall time;
            // headless sim time does not advance meanwhile, so runs are
            // reproducible regardless of machine load (and of ASan)
            if(!nav.waiting_for_route()) {
                clock.advance_fixed(opts.fps);
            }
            // a finished search is applied here, before step(), like the old
            // per-frame poll (keeps event times identical)
            co_await coop::yield();
            frame(1.0 / opts.fps);
            const auto t_step = ticks_ns();
            // no vsync here, so nothing else stops the CPU from queueing frames
            // far ahead of the GPU; the next texture upload (a new label's
            // glyphs) then waits for the whole backlog (0.5-2 s stalls seen).
            // Waiting for the GPU here, like vsync does on the HU, also makes
            // --stats include the GPU time.
            renderer->finish();
            const auto t_end = ticks_ns();
            update_stats(t_end - t0);
            if(opts.stats && t_end - t0 > 33'000'000ull) {
                LOG_INFO(logger, "SLOW frame {:.1f} ms: step {:.1f} (map cpu {:.1f}), gpu wait {:.1f}; main L{} {} verts, panel L{} {} verts; glyphs {} (t={:.1f})",
                         (t_end - t0) / 1e6, (t_step - t0) / 1e6, nav.prof_map_ns / 1e6, (t_end - t_step) / 1e6, nav.prof_main_level, nav.prof_main_verts,
                         nav.prof_panel_level, nav.prof_panel_verts, text.glyphs.size(), clock.sim_time);
            }
            if(cap_ns > 0) {
                next_frame += cap_ns;
                const auto now = ticks_ns();
                if(next_frame > now) {
                    co_await coop::sleep(std::chrono::nanoseconds(next_frame - now));
                } else if(now - next_frame > cap_ns) {
                    next_frame = now; // fell behind: don't try to catch up
                }
            }
            // cap on schedule time so a paused sim still terminates
            if(opts.max_sim_time > 0 && clock.sched_time >= opts.max_sim_time) {
                LOG_INFO(logger, "reached max_sim_time");
                running = false;
            }
            if(nav.arrived_at >= 0 && clock.sim_time - nav.arrived_at > 2.0) {
                LOG_INFO(logger, "stopping 2s after arrival");
                running = false;
            }
        }
    } else {
        auto prev = ticks_ns();
        while(running) {
            const auto now = ticks_ns();
            auto       dt  = (now - prev) / 1e9;
            prev           = now;
            if(dt > 0.1) {
                dt = 0.1;
            }
            clock.advance_realtime(dt);
            frame(dt);
            display->swap();
            update_stats(ticks_ns() - now);
            if(opts.max_sim_time > 0 && clock.sched_time >= opts.max_sim_time) {
                running = false;
            }
            co_await display->presented;
            if(frame_no == 1) {
                LOG_INFO(logger, "first frame on screen"); // the log clock starts with the process
            }
        }
    }
    nav.stop();
    auto& runner = *(co_await coop::reveal_runner());
    runner.cancel_task(display_events);
    runner.cancel_task(signal_events);
    if(phone.http.listen_fd.as_handle() >= 0) {
        runner.cancel_task(http_events);
    }
    runner.cancel_task(persist_events);
    runner.cancel_task(bt_events);
    phone.save_settings_if_changed(); // the last second's changes
}

auto App::deinit() -> void {
    if(renderer != nullptr) {
        music.deinit();
        hud.deinit();
        for(auto& c : toast_covers) {
            if(c.tex != 0) {
                glDeleteTextures(1, &c.tex);
            }
        }
    }
    sound.deinit();
    text.deinit();
    if(renderer != nullptr) {
        renderer->deinit();
    }
    display.reset();
}
