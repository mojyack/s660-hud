#include "app.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <sstream>

#include <SDL3/SDL.h>
#include <SDL3_ttf/SDL_ttf.h>

#include "colors.hpp"
#include "log.hpp"
#include "presets.hpp"

namespace {
constexpr auto default_font = "/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc";
constexpr auto default_bold = "/usr/share/fonts/noto-cjk/NotoSansCJK-Bold.ttc";
constexpr auto eta_base_sod = 12.0 * 3600.0; // ETA clock starts at 12:00 (sim)

// meters-per-pixel from speed: tighter zoom in town, wider on the open road (§3).
auto zoom_for_speed(const double mps) -> double {
    const auto kmh = mps * 3.6;
    return std::max(3.0, std::min(14.0, 3.0 + kmh * 0.09));
}

auto key_name_from_sdl(const SDL_Keycode k) -> std::string {
    switch(k) {
    case SDLK_H:
        return "H";
    case SDLK_1:
        return "1";
    case SDLK_2:
        return "2";
    case SDLK_3:
        return "3";
    case SDLK_F:
        return "F";
    case SDLK_P:
        return "P";
    case SDLK_D:
        return "D";
    case SDLK_S:
        return "S";
    case SDLK_Q:
        return "Q";
    case SDLK_ESCAPE:
        return "Esc";
    default:
        return "";
    }
}
} // namespace

auto App::init(const Options& o) -> bool {
    opts = o;

    // resolve the route endpoints (preset or explicit)
    auto from = LatLon{34.0, 133.5}; // somewhere in Shikoku, until set
    if(!opts.preset.empty()) {
        const auto p = find_preset(opts.preset);
        if(!p) {
            LOG_ERROR(logger, "unknown preset '{}'", opts.preset);
            return false;
        }
        from      = p->from;
        dest      = p->to;
        have_dest = true;
        LOG_INFO(logger, "preset '{}': {}", p->name, p->desc);
    }
    if(opts.from) {
        from = *opts.from;
    }
    if(opts.to) {
        dest      = *opts.to;
        have_dest = true;
    }
    if(opts.from && !opts.to && opts.preset.empty()) {
        LOG_WARN(logger, "--from without --to: no route will be searched");
        have_dest = false;
    }

    if(opts.headless && std::getenv("SDL_VIDEO_DRIVER") == nullptr) {
        setenv("SDL_VIDEO_DRIVER", "offscreen", 1);
        LOG_INFO(logger, "headless: SDL_VIDEO_DRIVER=offscreen");
    }

    if(!SDL_Init(SDL_INIT_VIDEO)) {
        LOG_ERROR(logger, "SDL_Init failed: {}", SDL_GetError());
        LOG_ERROR(logger, "hint: with SDL_VIDEO_DRIVER=kmsdrm an HDMI display must be connected; "
                          "for a desktop set SDL_VIDEO_DRIVER=wayland, or use --headless");
        return false;
    }
    if(!TTF_Init()) {
        LOG_ERROR(logger, "TTF_Init failed: {}", SDL_GetError());
        return false;
    }
    if(!create_window()) {
        return false;
    }

    renderer = std::make_unique<Renderer>(sdl);
    const auto reg  = opts.font.empty() ? default_font : opts.font.c_str();
    const auto bold = opts.font.empty() ? default_bold : opts.font.c_str();
    if(!text.init(sdl, reg, bold)) {
        LOG_ERROR(logger, "font init failed (regular={}, bold={}): {}", reg, bold, SDL_GetError());
        return false;
    }

    sound.init(!opts.headless);
    map = std::make_unique<PlaceholderMap>();
    router.start(std::make_unique<StubRouter>());

    if(opts.speed != 1) {
        LOG_INFO(logger, "initial speed x{}", clock.set_speed(opts.speed));
    }
    if(opts.headless && opts.max_sim_time <= 0) {
        opts.max_sim_time = 60;
        LOG_WARN(logger, "headless without --max-sim-time: capping at {}s", opts.max_sim_time);
    }

    gnss.set_fallback(from);
    last_fix.pos = from;
    if(have_dest) {
        request_route(from);
    }
    if(!opts.script.empty()) {
        load_script(opts.script);
    }

    LOG_INFO(logger, "init done: {} mode, driver={}, canvas {}x{}",
             opts.headless ? "headless" : "windowed",
             SDL_GetCurrentVideoDriver() ? SDL_GetCurrentVideoDriver() : "?", canvas_w, canvas_h);
    return true;
}

auto App::create_window() -> bool {
    auto flags = SDL_WindowFlags(0);
    auto ww    = canvas_w * 2;
    auto wh    = canvas_h * 2;
    auto pres  = SDL_LOGICAL_PRESENTATION_INTEGER_SCALE;
    if(opts.headless) {
        ww   = canvas_w;
        wh   = canvas_h;
        pres = SDL_LOGICAL_PRESENTATION_STRETCH;
    } else if(opts.hu) {
        flags = SDL_WINDOW_FULLSCREEN;
        pres  = SDL_LOGICAL_PRESENTATION_STRETCH; // HU: 480x272 -> 720x480
    } else if(opts.fullscreen) {
        flags = SDL_WINDOW_FULLSCREEN;
    } else {
        flags = SDL_WINDOW_RESIZABLE;
    }
    if(!SDL_CreateWindowAndRenderer("s660-nav", ww, wh, flags, &window, &sdl)) {
        LOG_ERROR(logger, "create window/renderer failed: {}", SDL_GetError());
        LOG_ERROR(logger, "hint: no display? use --headless, or set SDL_VIDEO_DRIVER (kmsdrm needs HDMI connected)");
        return false;
    }
    SDL_SetRenderVSync(sdl, opts.headless ? 0 : 1);
    SDL_SetRenderLogicalPresentation(sdl, canvas_w, canvas_h, pres);
    SDL_SetDefaultTextureScaleMode(sdl, SDL_SCALEMODE_LINEAR);
    SDL_SetRenderDrawBlendMode(sdl, SDL_BLENDMODE_BLEND);
    return true;
}

auto App::request_route(const LatLon from) -> void {
    if(!have_dest) {
        return;
    }
    req_id  = router.request(from, dest, options);
    routing = true;
    LOG_INFO(logger, "route request #{}: toll={} wind={} wide={}", req_id, options.use_tolls, options.winding, options.wide);
}

auto App::poll_router() -> void {
    auto route = router.poll();
    if(!route) {
        return;
    }
    routing = false;
    LOG_INFO(logger, "route ready: {:.1f} km, {} maneuvers", route->length_m / 1000.0, route->maneuvers.size());
    current_route = *route;
    gnss.set_route(route->shape);
    tracker.set_route(*route);
    arrived_at = -1;
}

auto App::load_script(const std::string& path) -> void {
    auto in = std::ifstream(path);
    if(!in) {
        LOG_WARN(logger, "cannot open script {}", path);
        return;
    }
    auto line = std::string();
    while(std::getline(in, line)) {
        const auto hash = line.find('#');
        if(hash != std::string::npos) {
            line.erase(hash);
        }
        auto ss  = std::istringstream(line);
        auto t   = 0.0;
        auto key = std::string();
        if(ss >> t >> key) {
            script.emplace_back(t, key);
        }
    }
    std::sort(script.begin(), script.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    LOG_INFO(logger, "script {}: {} entries", path, script.size());
}

auto App::dispatch_script(const double sim_time) -> void {
    while(script_idx < script.size() && script[script_idx].first <= sim_time) {
        const auto& key = script[script_idx].second;
        LOG_INFO(logger, "script @ t={:.2f}: key {}", script[script_idx].first, key);
        handle_key(key);
        script_idx += 1;
    }
}

auto App::handle_key(const std::string& key) -> void {
    if(key == "H") {
        north_up = !north_up;
        LOG_INFO(logger, "key H: {}", north_up ? "north-up" : "heading-up");
    } else if(key == "1") {
        options.use_tolls = !options.use_tolls;
        LOG_INFO(logger, "key 1: use_tolls={}", options.use_tolls);
        request_route(last_fix.pos);
    } else if(key == "2") {
        options.winding = !options.winding;
        LOG_INFO(logger, "key 2: winding={}", options.winding);
        request_route(last_fix.pos);
    } else if(key == "3") {
        options.wide = !options.wide;
        LOG_INFO(logger, "key 3: wide={}", options.wide);
        request_route(last_fix.pos);
    } else if(key == "F") {
        LOG_INFO(logger, "key F: fast-forward x{}", clock.cycle_speed());
    } else if(key == "P") {
        LOG_INFO(logger, "key P: {}", clock.toggle_pause() ? "paused" : "resumed");
    } else if(key == "D") {
        gnss.deviate();
        LOG_INFO(logger, "key D: deviate");
    } else if(key == "S") {
        pending_shot = true;
        LOG_INFO(logger, "key S: screenshot queued");
    } else if(key == "Q" || key == "Esc") {
        running = false;
        LOG_INFO(logger, "key {}: quit", key);
    } else {
        LOG_WARN(logger, "unknown key '{}'", key);
    }
}

auto App::build_ui_state(const TrackState& track) const -> UiState {
    auto s        = UiState{};
    s.has_route   = tracker.active();
    s.routing     = routing;
    s.north_up    = north_up;
    s.paused      = clock.is_paused();
    s.speed_mult  = clock.speed();
    s.use_tolls   = options.use_tolls;
    s.winding     = options.winding;
    s.wide        = options.wide;
    s.speed_mps   = last_fix.speed;
    if(s.has_route) {
        s.approaching    = track.approaching;
        s.arrived        = track.arrived;
        s.dist_to_next_m = track.dist_to_next_m;
        s.remaining_m    = track.remaining_m;
        s.eta_clock_sec  = eta_base_sod + clock.now() + track.eta_s;
        if(track.next_maneuver < current_route.maneuvers.size()) {
            const auto& m     = current_route.maneuvers[track.next_maneuver];
            s.next_dir        = m.dir;
            s.next_is_highway = m.is_highway;
            s.next_road       = m.road_name;
            s.next_toward     = m.toward;
        }
    }
    return s;
}

auto App::render(const UiState& ui_state, const MapView& view) -> void {
    SDL_SetRenderDrawColor(sdl, colors::bg1.r, colors::bg1.g, colors::bg1.b, 255);
    SDL_RenderClear(sdl);

    map->draw(*renderer, view, canvas_w, canvas_h);

    // own-vehicle marker (small arrow); heading-up points up, north-up rotates
    const auto vx = canvas_w / 2.f;
    const auto vy = view.north_up ? canvas_h / 2.f : canvas_h * 0.62f;
    const auto ang = (view.north_up ? view.heading_deg : 0.0) * geo::deg2rad;
    const auto ca  = std::cos(ang);
    const auto sa  = std::sin(ang);
    const auto rot = [&](const float x, const float y) {
        return SDL_FPoint{vx + float(x * ca - y * sa), vy + float(x * sa + y * ca)};
    };
    renderer->triangle(rot(0, -10), rot(-7, 8), rot(7, 8), colors::car);

    ui.draw(*renderer, text, ui_state, canvas_w, canvas_h);
    text.frame_end();
}

auto App::save_png(const std::string& path) -> void {
    auto* const surf = SDL_RenderReadPixels(sdl, nullptr);
    if(surf == nullptr) {
        LOG_WARN(logger, "read pixels failed: {}", SDL_GetError());
        return;
    }
    if(!SDL_SavePNG(surf, path.c_str())) {
        LOG_WARN(logger, "save png {} failed: {}", path, SDL_GetError());
    }
    SDL_DestroySurface(surf);
}

auto App::screenshot(const std::string& dir) -> void {
    const auto now = std::time(nullptr);
    auto       tmv = std::tm{};
    localtime_r(&now, &tmv);
    auto name = std::array<char, 64>();
    std::strftime(name.data(), name.size(), "screenshot-%Y%m%d-%H%M%S.png", &tmv);
    const auto path = (dir.empty() ? std::string(".") : dir) + "/" + name.data();
    save_png(path);
    LOG_INFO(logger, "screenshot: {}", path);
}

auto App::step() -> void {
    const auto now = clock.now();
    dispatch_script(clock.sched()); // schedule time, so a scripted resume is never stranded
    poll_router();

    last_fix = gnss.sample(now);

    auto events = std::vector<GuidanceEvent>();
    const auto track = tracker.update(last_fix, now, events);
    for(const auto& e : events) {
        switch(e.kind) {
        case GuidanceKind::prenotice:
            sound.play(Se::prenotice, now);
            break;
        case GuidanceKind::imminent:
            sound.play(Se::imminent, now);
            break;
        case GuidanceKind::pass:
            sound.play(Se::pass, now);
            break;
        case GuidanceKind::arrive:
            sound.play(Se::arrive, now);
            break;
        case GuidanceKind::reroute:
            sound.play(Se::reroute, now);
            LOG_INFO(logger, "reroute from {:.5f},{:.5f}", last_fix.pos.lat, last_fix.pos.lon);
            request_route(last_fix.pos);
            break;
        }
    }
    if(track.arrived && arrived_at < 0) {
        arrived_at = now;
        LOG_INFO(logger, "arrived at t={:.2f}", now);
    }

    const auto ui_state = build_ui_state(track);
    const auto view     = MapView{last_fix.pos, last_fix.heading, zoom_for_speed(last_fix.speed), north_up};
    render(ui_state, view);

    if(!opts.record_dir.empty() && opts.record_every > 0 && (frame_no % opts.record_every) == 0) {
        auto name = std::array<char, 64>();
        std::snprintf(name.data(), name.size(), "/frame-%06ld.png", frame_no / opts.record_every);
        save_png(opts.record_dir + name.data());
    }
    if(pending_shot) {
        screenshot(opts.record_dir);
        pending_shot = false;
    }
    if(!opts.headless) {
        SDL_RenderPresent(sdl);
    }
    frame_no += 1;
}

auto App::update_stats(const uint64_t frame_ns) -> void {
    if(!opts.stats) {
        return;
    }
    const auto now = SDL_GetTicksNS();
    if(stat_wall0 == 0) {
        stat_wall0 = now;
    }
    stat_frames += 1;
    stat_max_ns = std::max(stat_max_ns, frame_ns);
    const auto elapsed = now - stat_wall0;
    if(elapsed >= 1'000'000'000ull) {
        const auto fps = stat_frames * 1e9 / double(elapsed);
        const auto avg = double(elapsed) / stat_frames / 1e6;
        LOG_INFO(logger, "stats: {:.1f} fps, avg {:.2f} ms, max {:.2f} ms (sim t={:.1f})",
                 fps, avg, stat_max_ns / 1e6, clock.now());
        stat_wall0  = now;
        stat_frames = 0;
        stat_max_ns = 0;
    }
}

auto App::run() -> int {
    if(opts.headless) {
        LOG_INFO(logger, "headless run: fps={}, max_sim_time={}s", opts.fps, opts.max_sim_time);
        while(running) {
            const auto t0 = SDL_GetTicksNS();
            clock.advance_fixed(opts.fps);
            step();
            update_stats(SDL_GetTicksNS() - t0);
            // cap on schedule time so a paused sim still terminates
            if(opts.max_sim_time > 0 && clock.sched() >= opts.max_sim_time) {
                LOG_INFO(logger, "reached max_sim_time");
                running = false;
            }
            if(arrived_at >= 0 && clock.now() - arrived_at > 2.0) {
                LOG_INFO(logger, "stopping 2s after arrival");
                running = false;
            }
        }
    } else {
        auto prev = SDL_GetTicksNS();
        while(running) {
            auto ev = SDL_Event{};
            while(SDL_PollEvent(&ev)) {
                if(ev.type == SDL_EVENT_QUIT) {
                    running = false;
                } else if(ev.type == SDL_EVENT_KEY_DOWN) {
                    const auto name = key_name_from_sdl(ev.key.key);
                    if(!name.empty()) {
                        handle_key(name);
                    }
                }
            }
            const auto now = SDL_GetTicksNS();
            auto       dt  = (now - prev) / 1e9;
            prev           = now;
            if(dt > 0.1) {
                dt = 0.1;
            }
            clock.advance_realtime(dt);
            step();
            update_stats(SDL_GetTicksNS() - now);
            if(opts.max_sim_time > 0 && clock.sched() >= opts.max_sim_time) {
                running = false;
            }
        }
    }
    LOG_INFO(logger, "run finished at sim t={:.2f}, {} frames", clock.now(), frame_no);
    return 0;
}

auto App::deinit() -> void {
    router.stop();
    sound.deinit();
    text.deinit();
    if(sdl != nullptr) {
        SDL_DestroyRenderer(sdl);
    }
    if(window != nullptr) {
        SDL_DestroyWindow(window);
    }
    TTF_Quit();
    SDL_Quit();
}
