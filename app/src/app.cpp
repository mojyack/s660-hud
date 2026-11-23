#include "app.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <format>
#include <fstream>
#include <sstream>

#include <SDL3/SDL.h>
#include <SDL3_ttf/SDL_ttf.h>
#include <unistd.h>

#include "colors.hpp"
#include "log.hpp"
#include "map/renderer.hpp"
#include "presets.hpp"
#include "valhalla-router.hpp"

namespace {
constexpr auto default_font = "/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc";
constexpr auto default_bold = "/usr/share/fonts/noto-cjk/NotoSansCJK-Bold.ttc";

// ground meters-per-pixel from speed: detailed in town, wide on the expressway
// (§3). Piecewise log-linear through (km/h, m/px) points chosen from the PNGs:
// <= 20 km/h ~2.5 (every side street), 40 ~4, 60 ~7, 80 ~14, >= 100 ~28. The
// app eases toward it (SmoothZoom), so speed changes never make it jump.
auto zoom_for_speed(const double mps) -> double {
    struct P {
        double kmh, mpp;
    };
    static constexpr P table[] = {{0, 2.5}, {20, 2.5}, {40, 4.0}, {60, 7.0}, {80, 14.0}, {100, 28.0}, {130, 34.0}};
    const auto         kmh     = mps * 3.6;
    if(kmh <= table[0].kmh) {
        return table[0].mpp;
    }
    for(auto i = size_t(1); i < std::size(table); i += 1) {
        if(kmh <= table[i].kmh) {
            const auto t = (kmh - table[i - 1].kmh) / (table[i].kmh - table[i - 1].kmh);
            return std::exp(std::log(table[i - 1].mpp) + (std::log(table[i].mpp) - std::log(table[i - 1].mpp)) * t);
        }
    }
    return std::end(table)[-1].mpp;
}

// enlarge panel scale: fit the car and the point (the point sits ~88 px above
// the bottom of the panel map), within a range per road type
// The map's level 1 ([4,10) m/px) carries every residential street; near its
// coarse end a city view holds ~200k vertices (Matsuyama at 9.5 m/px, against
// 20k on level 2 at 10.5), which the Pi's GPU cannot draw in 33 ms. A target
// inside (6.5, 10.5) goes to the nearer edge, so the view only passes through
// that band while zooming (~1 s) and never rests in it.
auto avoid_dense_band(const double mpp) -> double {
    constexpr auto lo = 6.5, hi = 10.5;
    if(mpp <= lo || mpp >= hi) {
        return mpp;
    }
    return mpp < std::sqrt(lo * hi) ? lo : hi;
}

auto panel_mpp(const double dist_m, const bool highway) -> double {
    return highway ? std::clamp(dist_m / 76.0, 3.0, 13.0) : std::clamp(dist_m / 76.0, 1.3, 4.0);
}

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
// to the executable's parent (so build-*/s660-nav finds nav/data from anywhere)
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

// Log why no display could be opened, in plain words: which SDL video driver
// was requested and whether any DRM connector (HDMI) reports a display.
// (outside the anonymous namespace on purpose: cutil's LOG_* macros parse the
// function name at compile time, and "{anonymous}::" breaks that under ASan)
static auto explain_display_failure() -> void {
    namespace fs          = std::filesystem;
    const auto* drv       = std::getenv("SDL_VIDEO_DRIVER");
    auto        connected = std::string();
    auto        ec        = std::error_code();
    for(const auto& e : fs::directory_iterator("/sys/class/drm", ec)) {
        auto in     = std::ifstream(e.path() / "status");
        auto status = std::string();
        if(in >> status && status == "connected") {
            connected += (connected.empty() ? "" : ", ") + e.path().filename().string();
        }
    }
    LOG_ERROR(logger, "no usable display. SDL_VIDEO_DRIVER={}; connected DRM outputs: {}",
              drv != nullptr ? drv : "(unset: auto)", connected.empty() ? "none (is HDMI plugged in?)" : connected);
    LOG_ERROR(logger, "hint: without a compositor run 'SDL_VIDEO_DRIVER=kmsdrm s660-nav --hu' with HDMI connected "
                      "(user needs access to /dev/dri, e.g. the 'video' group); inside sway use "
                      "SDL_VIDEO_DRIVER=wayland; with no display at all use --headless");
}

auto App::init(const Options& o) -> bool {
    opts          = o;
    opts.data_dir = resolve_data_dir(opts.data_dir);
    LOG_INFO(logger, "data dir: {}", opts.data_dir);
    if(!opts.record_dir.empty()) {
        auto ec = std::error_code();
        std::filesystem::create_directories(opts.record_dir, ec); // --record DIR may not exist yet
    }

    // ETA clock: local wall time at start; headless uses a fixed 12:00 so
    // recordings are reproducible
    if(opts.headless) {
        eta_base_sod = 12.0 * 3600.0;
    } else {
        const auto now = std::time(nullptr);
        auto       tmv = std::tm{};
        localtime_r(&now, &tmv);
        eta_base_sod = tmv.tm_hour * 3600.0 + tmv.tm_min * 60.0 + tmv.tm_sec;
    }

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
        options   = p->options;
        LOG_INFO(logger, "preset '{}': {}", p->name, p->desc);
    }
    if(opts.from) {
        from = *opts.from;
    }
    if(opts.to) {
        dest      = *opts.to;
        have_dest = true;
    }
    if(!opts.cond.empty() && !apply_cond(opts.cond)) {
        return false;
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
        LOG_ERROR(logger, "SDL_Init(video) failed: {}", SDL_GetError());
        explain_display_failure();
        return false;
    }
    if(!TTF_Init()) {
        LOG_ERROR(logger, "TTF_Init failed: {}", SDL_GetError());
        return false;
    }
    if(!create_window()) {
        return false;
    }

    renderer        = std::make_unique<Renderer>(sdl);
    const auto reg  = opts.font.empty() ? default_font : opts.font.c_str();
    const auto bold = !opts.font_bold.empty() ? opts.font_bold.c_str() : opts.font.empty() ? default_bold
                                                                                           : opts.font.c_str();
    if(!text.init(sdl, reg, bold)) {
        LOG_ERROR(logger, "font init failed (regular={}, bold={}): {}", reg, bold, SDL_GetError());
        return false;
    }

    // NAV_ICON_SHEET=<png>: draw every maneuver icon once and exit (UI check)
    if(const auto* const e = std::getenv("NAV_ICON_SHEET"); e != nullptr && e[0] != '\0') {
        draw_icon_sheet(e);
        return false;
    }
    sound.init(!opts.headless);
    open_map();
    {
        // Valhalla tiles: <data>/valhalla/valhalla.json (task 05). Without them
        // fall back to the stub so the rest of the app still runs.
        const auto cfg = (std::filesystem::path(opts.data_dir) / "valhalla" / "valhalla.json").string();
        if(std::filesystem::exists(cfg)) {
            LOG_INFO(logger, "router: valhalla ({})", cfg);
            router.start(std::make_unique<ValhallaRouter>(cfg));
            detour_router = std::make_unique<ValhallaRouter>(cfg);
        } else {
            LOG_WARN(logger, "router: {} not found, using the stub router (build tiles with valhalla/build-tiles.sh)", cfg);
            router.start(std::make_unique<StubRouter>());
            detour_router = std::make_unique<StubRouter>();
        }
    }

    if(opts.speed != 1) {
        LOG_INFO(logger, "initial speed x{}", clock.set_speed(opts.speed));
    }
    if(opts.headless && opts.max_sim_time <= 0) {
        opts.max_sim_time = 60;
        LOG_WARN(logger, "headless without --max-sim-time: capping at {}s", opts.max_sim_time);
    }

    gnss.set_fallback(from);
    // verification knobs (env, so the option parser stays untouched):
    //   NAV_GNSS_NOISE=<m>  gaussian position noise (sigma), default off
    //   NAV_DRIVE_LOG=<s>   log speed / next maneuver distance every <s> sim seconds
    if(const auto* const e = std::getenv("NAV_GNSS_NOISE"); e != nullptr && std::atof(e) > 0) {
        gnss.noise_m = std::atof(e);
        LOG_INFO(logger, "gnss: position noise sigma {} m", std::atof(e));
    }
    if(const auto* const e = std::getenv("NAV_DRIVE_LOG"); e != nullptr && std::atof(e) > 0) {
        drive_log_every = std::atof(e);
    }
    last_fix.pos = from;
    if(have_dest) {
        request_route(from);
    }
    if(!opts.script.empty()) {
        load_script(opts.script);
    }

    const auto* const drv   = SDL_GetCurrentVideoDriver();
    const auto* const rname = SDL_GetRendererName(sdl);
    LOG_INFO(logger, "init done: {} mode, video={}, renderer={}, canvas {}x{}",
             opts.headless ? "headless" : "windowed", drv != nullptr ? drv : "?",
             rname != nullptr ? rname : "?", canvas_w, canvas_h);
    return true;
}

// map file: $NAV_MAP, else <data>/map/shikoku.nmap, else the first *.nmap in
// <data>/map. Falls back to the placeholder grid when none can be opened.
auto App::open_map() -> void {
    namespace fs = std::filesystem;
    auto path    = std::string();
    if(const auto* const env = std::getenv("NAV_MAP"); env != nullptr && env[0] != '\0') {
        path = env;
    } else {
        const auto dir = fs::path(opts.data_dir) / "map";
        path           = (dir / "shikoku.nmap").string();
        auto ec        = std::error_code();
        if(!fs::exists(path, ec) && fs::is_directory(dir, ec)) {
            for(const auto& e : fs::directory_iterator(dir, ec)) {
                if(e.path().extension() == ".nmap") {
                    path = e.path().string();
                    break;
                }
            }
        }
    }
    auto tiles = std::make_unique<TileMap>();
    if(tiles->open(path)) {
        tiles->text   = &text;
        tile_map      = tiles.get();
        const auto sw = tiles->extent_sw();
        const auto ne = tiles->extent_ne();
        LOG_INFO(logger, "map: {} (lat {:.3f}..{:.3f}, lon {:.3f}..{:.3f})", path, sw.lat, ne.lat, sw.lon, ne.lon);
        map = std::move(tiles);
    } else {
        LOG_WARN(logger, "map: {}; using the placeholder grid (build tiles with scripts/build-maptiles.sh)", tiles->err);
        map = std::make_unique<PlaceholderMap>();
    }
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
        explain_display_failure();
        return false;
    }
    if(opts.hu || opts.fullscreen) {
        SDL_HideCursor();
    }
    SDL_SetRenderVSync(sdl, opts.headless ? 0 : 1);
    SDL_SetRenderLogicalPresentation(sdl, canvas_w, canvas_h, pres);
    SDL_SetDefaultTextureScaleMode(sdl, SDL_SCALEMODE_LINEAR);
    SDL_SetRenderDrawBlendMode(sdl, SDL_BLENDMODE_BLEND);
    return true;
}

auto App::apply_cond(const std::string& list) -> bool {
    auto ss  = std::istringstream(list);
    auto tok = std::string();
    while(std::getline(ss, tok, ',')) {
        if(tok == "toll") {
            options.use_tolls = true;
        } else if(tok == "notoll") {
            options.use_tolls = false;
        } else if(tok == "winding") {
            options.winding = true;
        } else if(tok == "nowinding") {
            options.winding = false;
        } else if(tok == "wide") {
            options.wide = true;
        } else if(tok == "nowide") {
            options.wide = false;
        } else if(!tok.empty()) {
            LOG_ERROR(logger, "--cond: unknown condition '{}'", tok);
            return false;
        }
    }
    return true;
}

auto App::request_route(const LatLon from, const std::optional<double> heading) -> void {
    if(!have_dest) {
        return;
    }
    req_id       = router.request(from, dest, options, heading);
    routing      = true;
    route_req_ns = SDL_GetTicksNS();
    LOG_INFO(logger, "route request #{}: toll={} wind={} wide={}{}", req_id, options.use_tolls, options.winding, options.wide,
             heading ? std::format(" heading={:.0f}", *heading) : std::string());
}

auto App::poll_router() -> void {
    auto route = router.poll();
    if(!route) {
        return;
    }
    routing = false;
    if(!route->error.empty() || route->empty()) {
        // keep driving the previous route (if any); just tell the user
        route_error    = route->error.empty() ? std::string("empty route") : route->error;
        route_error_at = real_time;
        LOG_WARN(logger, "route #{} failed: {}", route->id, route_error);
        return;
    }
    route_error.clear();
    LOG_INFO(logger, "route ready: {:.1f} km, {:.0f} s, {} maneuvers", route->length_m / 1000.0, route->duration_s, route->maneuvers.size());
    current_route  = std::move(*route);
    route_cum      = geo::cumulative_lengths(current_route.shape);
    along_m        = 0;
    panel_zoom_for = SIZE_MAX;
    gnss.set_route(current_route);
    tracker.set_route(current_route);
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
    // re-search from where we are: keep the direction of travel once moving
    const auto moving_heading = [this]() -> std::optional<double> {
        if(tracker.has) {
            LOG_INFO(logger, "REROUTE reason=options t={:.2f}", clock.sim_time);
        }
        if(last_fix.valid && last_fix.speed > 1.0 && tracker.has) {
            return last_fix.heading;
        }
        return std::nullopt;
    };
    if(key == "H") {
        north_up = !north_up;
        LOG_INFO(logger, "key H: {}", north_up ? "north-up" : "heading-up");
    } else if(key == "1") {
        options.use_tolls = !options.use_tolls;
        LOG_INFO(logger, "key 1: use_tolls={}", options.use_tolls);
        request_route(last_fix.pos, moving_heading());
    } else if(key == "2") {
        options.winding = !options.winding;
        LOG_INFO(logger, "key 2: winding={}", options.winding);
        request_route(last_fix.pos, moving_heading());
    } else if(key == "3") {
        options.wide = !options.wide;
        LOG_INFO(logger, "key 3: wide={}", options.wide);
        request_route(last_fix.pos, moving_heading());
    } else if(key == "F") {
        LOG_INFO(logger, "key F: fast-forward x{}", clock.cycle_speed());
    } else if(key == "P") {
        LOG_INFO(logger, "key P: {}", clock.toggle_pause() ? "paused" : "resumed");
    } else if(key == "D") {
        deviate();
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

// D key: miss the next turn. A detour (the road straight on, task 06) is asked
// from a second router synchronously; DummyGnss splices it into its path, and
// RouteTracker then sees us leave the route and requests a reroute.
auto App::deviate() -> void {
    if(!tracker.has || current_route.empty() || detour_router == nullptr) {
        LOG_WARN(logger, "key D: no route to leave");
        return;
    }
    if(gnss.diverted) {
        LOG_WARN(logger, "key D: already leaving the route");
        return;
    }
    const auto t0   = SDL_GetTicksNS();
    auto       plan = plan_detour(*detour_router, current_route, gnss.along, last_fix.speed, options);
    const auto sec  = (SDL_GetTicksNS() - t0) / 1e9;
    if(!plan) {
        LOG_WARN(logger, "key D: no turn ahead to miss");
        return;
    }
    const auto& m = current_route.maneuvers[plan->maneuver];
    LOG_INFO(logger, "DEVIATE maneuver=#{} type={}/{} how={} dist={:.0f}m detour={:.0f}m planned in {:.3f}s t={:.2f}", plan->maneuver,
             maneuver_type_name(m.type), turn_dir_name(m.dir), plan->how, plan->dist_ahead_m,
             geo::polyline_length_m(plan->detour.shape), sec, clock.sim_time);
    gnss.divert(plan->detour);
}

auto App::log_guidance(const GuidanceEvent& e) -> void {
    const auto& ms = current_route.maneuvers;
    switch(e.kind) {
    case GuidanceKind::prenotice:
    case GuidanceKind::imminent:
    case GuidanceKind::pass:
        if(e.maneuver_index < ms.size()) {
            const auto& m = ms[e.maneuver_index];
            LOG_INFO(logger, "GUIDE {} maneuver=#{} type={}/{}{} dist={:.0f}m t={:.2f}", guidance_kind_name(e.kind), e.maneuver_index,
                     maneuver_type_name(m.type), turn_dir_name(m.dir), m.is_highway ? " hw" : "", e.dist_m, e.time);
        }
        break;
    case GuidanceKind::arrive:
        LOG_INFO(logger, "ARRIVE t={:.2f} dist_to_dest={:.1f}m", e.time, e.dist_m);
        break;
    case GuidanceKind::reroute:
        LOG_INFO(logger, "REROUTE reason=offroute t={:.2f} off={:.0f}m", e.time, e.dist_m);
        break;
    }
}

auto App::junction_for(const size_t maneuver) -> const std::string& {
    if(junction_route != current_route.id || junction_maneuver != maneuver) {
        junction_route    = current_route.id;
        junction_maneuver = maneuver;
        junction_name.clear();
        const auto& ms = current_route.maneuvers;
        if(maneuver < ms.size()) {
            junction_name = ms[maneuver].junction;
            // general roads: Valhalla rarely has the name; take a named traffic
            // signal within 40 m of the point from the map
            if(junction_name.empty() && tile_map != nullptr && !ms[maneuver].is_highway &&
               ms[maneuver].type != ManeuverType::destination && !current_route.shape.empty()) {
                const auto idx = std::min(ms[maneuver].shape_index, current_route.shape.size() - 1);
                junction_name  = tile_map->nearest_label(nmap::LabelKind::junction, current_route.shape[idx], 40.0);
            }
        }
    }
    return junction_name;
}

auto App::build_ui_state(const TrackState& track) -> UiState {
    auto s      = UiState{};
    s.has_route = tracker.has;
    s.routing   = routing;
    if(!route_error.empty() && real_time - route_error_at < 6.0) {
        s.error = route_error;
    }
    s.north_up   = north_up;
    s.paused     = clock.paused;
    s.speed_mult = clock.speed();
    s.use_tolls  = options.use_tolls;
    s.winding    = options.winding;
    s.wide       = options.wide;
    s.speed_mps  = last_fix.speed;
    if(s.has_route) {
        s.approaching = track.approaching;
        s.arrived     = track.arrived;
        s.rerouting   = track.rerouting;
        // away from the route already before the tracker's 3 s confirmation:
        // tell the user at once, and close the panel (its countdown would sit at 0m)
        s.off_route = (!track.on_route || track.off_route_m > RouteTracker::off_dist_m) && !track.arrived;
        if(s.off_route) {
            s.approaching = false;
        }
        s.rerouted       = !s.rerouting && !s.off_route && real_time < rerouted_until;
        s.dist_to_next_m = track.dist_to_next_m;
        s.remaining_m    = track.remaining_m;
        s.eta_clock_sec  = eta_base_sod + clock.sim_time + track.eta_s;
        if(track.next_maneuver < current_route.maneuvers.size()) {
            const auto& m      = current_route.maneuvers[track.next_maneuver];
            s.next_type        = m.type;
            s.next_dir         = m.dir;
            s.next_turn_degree = m.turn_degree;
            s.next_is_highway  = m.is_highway;
            s.next_road        = m.road_name;
            s.next_ref         = m.road_ref;
            // "33 方面" under a [33] shield says nothing new
            s.next_toward   = m.toward == m.road_ref ? std::string() : m.toward;
            s.next_junction = junction_for(track.next_maneuver);
            if(s.approaching) {
                s.panel_box_side = panel_box_side(s, track.next_maneuver);
            }
        }
    }
    return s;
}

// the enlarge panel's view of `maneuver`: centred on the point (88 px above
// the bottom of `rect`); heading-up turns the approach (the last ~30 m before
// the point) up
auto App::panel_view(const size_t maneuver, const SDL_FRect rect) const -> std::optional<MapView> {
    const auto& m = current_route.maneuvers;
    if(maneuver >= m.size() || current_route.shape.empty() || route_cum.size() != current_route.shape.size()) {
        return std::nullopt;
    }
    const auto idx      = std::min(m[maneuver].shape_index, current_route.shape.size() - 1);
    const auto pt       = current_route.shape[idx];
    const auto before   = geo::point_at(current_route.shape, route_cum, route_cum[idx] - 30.0);
    const auto approach = geo::distance_m(before, pt) > 1.0 ? geo::bearing_deg(before, pt) : last_fix.heading;
    auto       pv       = MapView{pt, north_up ? 0.0 : approach, panel_zoom.current(), north_up};
    pv.anchor_x         = rect.x + rect.w / 2;
    pv.anchor_y         = rect.y + rect.h - 88;
    return pv;
}

// which top corner of the panel map the big arrow goes in (-1 left, +1
// right, 0 = no preference): the one the route covers less. The route is
// sampled every ~3 px from the car (or 120 px before the point) to 250 px past
// the point, so both the approach and the way out stay visible.
auto App::panel_box_side(const UiState& s, const size_t maneuver) const -> int {
    const auto rect = Ui::panel_map_rect(canvas_w, canvas_h);
    const auto pv   = panel_view(maneuver, rect);
    if(!pv) {
        return 0;
    }
    auto ls           = s;
    ls.panel_box_side = -1;
    const auto lb     = Ui::panel_arrow_rect(ls, canvas_w, canvas_h);
    ls.panel_box_side = 1;
    const auto rb     = Ui::panel_arrow_rect(ls, canvas_w, canvas_h);
    const auto idx    = std::min(current_route.maneuvers[maneuver].shape_index, current_route.shape.size() - 1);
    const auto step   = 3.0 * pv->zoom_mpp;
    const auto from   = std::max(std::min(along_m, route_cum[idx]), route_cum[idx] - 120.0 * pv->zoom_mpp);
    const auto to     = std::min(route_cum.back(), route_cum[idx] + 250.0 * pv->zoom_mpp);
    const auto in     = [](const SDL_FRect& r, const SDL_FPoint p) {
        return p.x >= r.x - 4 && p.x <= r.x + r.w + 4 && p.y >= r.y - 4 && p.y <= r.y + r.h + 4;
    };
    auto nl = 0, nr = 0;
    for(auto d = from; d <= to; d += step) {
        const auto p = map->project(*pv, canvas_w, canvas_h, geo::point_at(current_route.shape, route_cum, d));
        nl += in(lb, p) ? 1 : 0;
        nr += in(rb, p) ? 1 : 0;
    }
    return nl == nr ? 0 : nl < nr ? -1
                                  : 1;
}

auto App::draw_route(const MapView& view, const int w, const int h, const bool emphasis) -> void {
    const auto& shape = current_route.shape;
    if(!tracker.has || shape.size() < 2 || route_cum.size() != shape.size()) {
        return;
    }
    project_route(view);
    // cull segments entirely off one side of the canvas (routes can have
    // thousands of points; only a few dozen are on screen)
    constexpr auto mg  = 16.f;
    const auto     off = [&](const SDL_FPoint a, const SDL_FPoint b) {
        return (a.x < -mg && b.x < -mg) || (a.y < -mg && b.y < -mg) ||
               (a.x > w + mg && b.x > w + mg) || (a.y > h + mg && b.y > h + mg);
    };
    // casing (2 px each side) under everything, then the fill: the part
    // already driven greyed out, the rest in the route colour
    const auto wfill = emphasis ? 8.f : 6.f;
    const auto ahead = emphasis ? colors::route_hi : colors::route;
    for(const auto pass : {0, 1}) {
        const auto wd = pass == 0 ? wfill + 4 : wfill;
        for(auto i = size_t(1); i < route_px.size(); i += 1) {
            auto a = route_px[i - 1];
            auto b = route_px[i];
            if(off(a, b)) {
                continue;
            }
            if(pass == 0) {
                geom.line(a, b, wd, colors::route_casing);
                geom.disc(a, wd / 2, colors::route_casing, 10);
                continue;
            }
            const auto c0 = route_cum[i - 1];
            const auto c1 = route_cum[i];
            if(c1 <= along_m) {
                geom.line(a, b, wd, colors::route_passed);
                geom.disc(a, wd / 2, colors::route_passed, 10);
            } else if(c0 >= along_m) {
                geom.line(a, b, wd, ahead);
                geom.disc(a, wd / 2, ahead, 10);
            } else {
                const auto t = float((along_m - c0) / std::max(1e-6, c1 - c0));
                const auto m = SDL_FPoint{a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t};
                geom.line(a, m, wd, colors::route_passed);
                geom.disc(a, wd / 2, colors::route_passed, 10);
                geom.line(m, b, wd, ahead);
                geom.disc(m, wd / 2, ahead, 10);
            }
        }
        const auto last = route_px.back();
        if(last.x > -mg && last.y > -mg && last.x < w + mg && last.y < h + mg) {
            geom.disc(last, wd / 2, pass == 0 ? colors::route_casing : ahead, 10);
        }
        geom.flush(*renderer);
    }
    // destination marker
    const auto d = route_px.back();
    if(d.x > -mg && d.y > -mg && d.x < w + mg && d.y < h + mg) {
        geom.disc(d, 8, colors::bg1);
        geom.disc(d, 6, colors::txt);
        geom.disc(d, 4, colors::red);
        geom.flush(*renderer);
    }
}

auto App::project_route(const MapView& view) -> void {
    route_px.clear();
    if(!tracker.has) {
        return;
    }
    for(const auto& p : current_route.shape) {
        route_px.push_back(map->project(view, canvas_w, canvas_h, p));
    }
}

// keep map labels off the route line and the car marker
auto App::set_label_keepout(const MapView& view, std::vector<SDL_FRect> mask, const float route_hw) -> void {
    if(tile_map == nullptr) {
        return;
    }
    const auto car = map->project(view, canvas_w, canvas_h, last_fix.pos);
    mask.push_back(SDL_FRect{car.x - 16, car.y - 16, 32, 32});
    tile_map->mask = mask;
    project_route(view);
    tile_map->avoid    = route_px;
    tile_map->avoid_hw = route_hw;
}

// the maneuver point in the enlarged view: a white ring on the route
auto App::draw_maneuver_point(const MapView& view, const size_t maneuver) -> void {
    const auto& ms = current_route.maneuvers;
    if(maneuver >= ms.size() || current_route.shape.empty()) {
        return;
    }
    const auto idx = std::min(ms[maneuver].shape_index, current_route.shape.size() - 1);
    const auto p   = map->project(view, canvas_w, canvas_h, current_route.shape[idx]);
    geom.ring(p, 6, 10, colors::bg1);
    geom.ring(p, 7, 9, colors::txt);
    geom.flush(*renderer);
}

namespace {
// polygon offset outward by d (miter joins); p is a simple polygon
auto offset_polygon(const std::array<SDL_FPoint, 4>& p, const float d) -> std::array<SDL_FPoint, 4> {
    auto area = 0.f;
    for(auto i = size_t(0); i < p.size(); i += 1) {
        const auto& a = p[i];
        const auto& b = p[(i + 1) % p.size()];
        area += a.x * b.y - b.x * a.y;
    }
    const auto sgn = area > 0 ? -1.f : 1.f;
    // outward normal of edge i (p[i] -> p[i+1])
    const auto normal = [&](const size_t i) {
        const auto& a  = p[i];
        const auto& b  = p[(i + 1) % p.size()];
        const auto  dx = b.x - a.x;
        const auto  dy = b.y - a.y;
        const auto  l  = std::sqrt(dx * dx + dy * dy);
        return SDL_FPoint{sgn * dy / l, -sgn * dx / l};
    };
    auto out = p;
    for(auto i = size_t(0); i < p.size(); i += 1) {
        const auto n0 = normal((i + p.size() - 1) % p.size());
        const auto n1 = normal(i);
        auto       mx = n0.x + n1.x;
        auto       my = n0.y + n1.y;
        const auto ml = std::sqrt(mx * mx + my * my);
        if(ml < 1e-4f) {
            continue;
        }
        mx /= ml;
        my /= ml;
        const auto cosh = mx * n1.x + my * n1.y; // cos of half the turn
        const auto len  = d / std::max(0.25f, cosh);
        out[i]          = {p[i].x + mx * len, p[i].y + my * len};
    }
    return out;
}
} // namespace

auto App::draw_car(const SDL_FPoint at, const double rot_deg) -> void {
    const auto ang = rot_deg * geo::deg2rad;
    const auto ca  = float(std::cos(ang));
    const auto sa  = float(std::sin(ang));
    const auto rot = [&](const SDL_FPoint q) {
        return SDL_FPoint{at.x + q.x * ca - q.y * sa, at.y + q.x * sa + q.y * ca};
    };
    // chevron (tip, right wing, notch, left wing), centred on the position;
    // dark rim + 2.5 px white border + green fill: visible on land, water,
    // roads and the route alike (§2-8, task 07)
    constexpr auto shape = std::array<SDL_FPoint, 4>{{{0, -12}, {9.5f, 10}, {0, 5}, {-9.5f, 10}}};
    const auto     layer = [&](const std::array<SDL_FPoint, 4>& q, const Color c) {
        geom.tri(rot(q[0]), rot(q[1]), rot(q[2]), c);
        geom.tri(rot(q[0]), rot(q[2]), rot(q[3]), c);
    };
    layer(offset_polygon(shape, 4.5f), colors::bg1);
    layer(offset_polygon(shape, 2.5f), colors::txt);
    layer(shape, colors::car);
    geom.flush(*renderer);
}

// --overview: north-up, scaled so the whole route (or --overview-box) fits
// above the info band, so screenshots of different search conditions line up
auto App::overview_view() const -> MapView {
    auto       lo  = LatLon{90, 180};
    auto       hi  = LatLon{-90, -180};
    const auto add = [&](const LatLon p) {
        lo.lat = std::min(lo.lat, p.lat);
        lo.lon = std::min(lo.lon, p.lon);
        hi.lat = std::max(hi.lat, p.lat);
        hi.lon = std::max(hi.lon, p.lon);
    };
    if(opts.overview_box) {
        add(opts.overview_box->first);
        add(opts.overview_box->second);
    } else if(current_route.shape.size() >= 2) {
        for(const auto& p : current_route.shape) {
            add(p);
        }
    } else {
        add(last_fix.pos);
        add(dest);
    }
    const auto     center  = LatLon{(lo.lat + hi.lat) / 2, (lo.lon + hi.lon) / 2};
    const auto     dx      = (hi.lon - lo.lon) * 111320.0 * std::cos(center.lat * geo::deg2rad);
    const auto     dy      = (hi.lat - lo.lat) * 110540.0;
    constexpr auto margin  = 16.f;
    const auto     top     = 26.f; // status line
    const auto     avail_w = canvas_w - 2 * margin;
    const auto     avail_h = canvas_h - Ui::band_h - top - margin - 20.f; // + the summary line
    const auto     mpp     = std::max({dx / avail_w, dy / avail_h, 2.0});
    auto           v       = MapView{center, 0.0, mpp, true};
    v.anchor_x             = canvas_w / 2.f;
    v.anchor_y             = top + avail_h / 2.f;
    return v;
}

auto App::draw_overview_overlay() -> void {
    const auto view = overview_view();
    // start / goal markers
    if(current_route.shape.size() >= 2) {
        const auto a = map->project(view, canvas_w, canvas_h, current_route.shape.front());
        const auto b = map->project(view, canvas_w, canvas_h, current_route.shape.back());
        renderer->arc(a.x, a.y, 0, 7, 0, 360, colors::bg1);
        renderer->arc(a.x, a.y, 0, 5, 0, 360, colors::green);
        renderer->arc(b.x, b.y, 0, 7, 0, 360, colors::bg1);
        renderer->arc(b.x, b.y, 0, 5, 0, 360, colors::red);
    }
    if(current_route.shape.size() < 2) {
        return;
    }
    // summary line: distance, time, toll, search conditions
    const auto& r    = current_route;
    const auto  min  = int(r.duration_s / 60 + 0.5);
    const auto  line = std::format("{:.1f}km {}:{:02d}  有料{}  [{}{}{}]", r.length_m / 1000.0, min / 60, min % 60,
                                   r.toll_m > 0 ? std::format("{:.1f}km", r.toll_m / 1000.0) : std::string("なし"),
                                   r.options.use_tolls ? "有料可" : "有料回避", r.options.winding ? " 曲" : "", r.options.wide ? " 広" : "");
    auto        tw = 0, th = 0;
    text.measure(FontSize::sm, line, &tw, &th);
    // just above the info band (the top-left corner is where routes often start)
    const auto y = canvas_h - Ui::band_h - th - 8.f;
    renderer->fill_rect(2, y - 2, tw + 10.f, th + 6.f, colors::band_bg);
    text.draw(FontSize::sm, line, 7, y, Align::left, colors::txt);
}

auto App::render(const UiState& ui_state, const TrackState& track) -> void {
    SDL_SetRenderDrawColor(sdl, colors::bg1.r, colors::bg1.g, colors::bg1.b, 255);
    SDL_RenderClear(sdl);

    const auto panel = Ui::panel_open(ui_state) && !opts.overview;

    // main map: follows the vehicle. Heading-up: eased heading, car low on
    // the screen (more road ahead); north-up: car in the middle of the map
    // area. While the panel is open the car moves to the right half's centre.
    auto view = opts.overview ? overview_view() : MapView{last_fix.pos, view_heading.deg, zoom.current(), north_up};
    if(!opts.overview) {
        const auto map_h = canvas_h - Ui::band_h;
        view.anchor_x    = float(canvas_w * (0.5 + 0.25 * panel_shift));
        view.anchor_y    = north_up ? (Ui::status_h + map_h) / 2 : map_h * 0.74f;
    }
    {
        auto us        = ui_state;
        us.approaching = panel;
        set_label_keepout(view, ui.chrome_rects(us, canvas_w, canvas_h), 5);
        if(tile_map != nullptr) {
            tile_map->slot = 0;
        }
    }
    // with the panel open only the right half of the main map is visible:
    // clip to it, so the map culls the hidden half (half the vertices)
    const auto right_half = SDL_Rect{canvas_w / 2, 0, canvas_w - canvas_w / 2, canvas_h};
    if(panel) {
        renderer->clip(&right_half);
    }
    auto map_t0 = SDL_GetTicksNS();
    map->draw(*renderer, view, canvas_w, canvas_h);
    auto map_ns      = SDL_GetTicksNS() - map_t0;
    prof_main_level  = tile_map != nullptr ? tile_map->stats.level : -1;
    prof_main_verts  = tile_map != nullptr ? tile_map->stats.verts : 0;
    prof_panel_level = -1;
    prof_panel_verts = 0;
    draw_route(view, canvas_w, canvas_h, false);
    // car marker: heading-up points (nearly) up, north-up rotates the marker only (§2-5)
    draw_car(map->project(view, canvas_w, canvas_h, last_fix.pos),
             (north_up || opts.overview) ? last_fix.heading : geo::angle_diff_deg(view.heading_deg, last_fix.heading));
    if(panel) {
        renderer->clip(nullptr);
    }

    // enlarged view around the next maneuver point (§2-6)
    const auto draw_panel_map = [&](const SDL_FRect rect) {
        const auto pvo = panel_view(track.next_maneuver, rect);
        if(!pvo) {
            return;
        }
        const auto pv       = *pvo;
        const auto approach = pv.heading_deg;
        set_label_keepout(pv, {Ui::panel_arrow_rect(ui_state, canvas_w, canvas_h), Ui::panel_tag_rect(ui_state, canvas_w, canvas_h)}, 6);
        if(tile_map != nullptr) {
            tile_map->slot = 1;
        }
        map_t0 = SDL_GetTicksNS();
        map->draw(*renderer, pv, canvas_w, canvas_h);
        map_ns += SDL_GetTicksNS() - map_t0;
        prof_panel_level = tile_map != nullptr ? tile_map->stats.level : -1;
        prof_panel_verts = tile_map != nullptr ? tile_map->stats.verts : 0;
        draw_route(pv, canvas_w, canvas_h, true);
        draw_maneuver_point(pv, track.next_maneuver);
        draw_car(map->project(pv, canvas_w, canvas_h, last_fix.pos),
                 north_up ? last_fix.heading : geo::angle_diff_deg(approach, last_fix.heading));
    };
    if(opts.overview) {
        auto us        = ui_state;
        us.approaching = false; // no enlarge panel over the overview
        ui.draw(*renderer, text, us, canvas_w, canvas_h, draw_panel_map);
        draw_overview_overlay();
    } else {
        ui.draw(*renderer, text, ui_state, canvas_w, canvas_h, draw_panel_map);
    }
    text.frame_end();
    prof_map_ns = map_ns;
    stat_map_ns += map_ns;
    stat_map_max_ns = std::max(stat_map_max_ns, map_ns);
}

auto App::draw_icon_sheet(const std::string& path) -> void {
    struct Item {
        ManeuverType t;
        TurnDir      d;
        int          deg;
        const char*  label;
    };
    static constexpr Item items[] = {
        {ManeuverType::turn, TurnDir::straight, 0, "直進"},
        {ManeuverType::turn, TurnDir::slight_right, 35, "斜め右"},
        {ManeuverType::turn, TurnDir::right, 90, "右折"},
        {ManeuverType::turn, TurnDir::sharp_right, 140, "鋭角右"},
        {ManeuverType::turn, TurnDir::slight_left, 325, "斜め左"},
        {ManeuverType::turn, TurnDir::left, 270, "左折"},
        {ManeuverType::turn, TurnDir::sharp_left, 220, "鋭角左"},
        {ManeuverType::turn, TurnDir::uturn, 180, "Uターン"},
        {ManeuverType::exit, TurnDir::slight_left, 340, "出口左"},
        {ManeuverType::exit, TurnDir::slight_right, 20, "出口右"},
        {ManeuverType::fork, TurnDir::slight_left, 340, "分岐左"},
        {ManeuverType::fork, TurnDir::slight_right, 20, "分岐右"},
        {ManeuverType::merge, TurnDir::slight_right, 10, "合流右"},
        {ManeuverType::merge, TurnDir::slight_left, 350, "合流左"},
        {ManeuverType::roundabout, TurnDir::right, 90, "環状 右"},
        {ManeuverType::roundabout, TurnDir::straight, 0, "環状 直"},
        {ManeuverType::roundabout, TurnDir::left, 270, "環状 左"},
        {ManeuverType::destination, TurnDir::none, 0, "目的地"},
    };
    renderer->vgrad(0, 0, canvas_w, canvas_h, colors::bg0, colors::bg1);
    auto b = GeomBatch();
    for(auto i = size_t(0); i < std::size(items); i += 1) {
        const auto cx = 40.f + float(i % 6) * 80.f;
        const auto cy = 38.f + float(i / 6) * 88.f;
        renderer->fill_rect(cx - 36, cy - 36, 72, 72, colors::band_bg);
        draw_maneuver_icon(b, cx, cy, 64, items[i].t, items[i].d, items[i].deg);
        b.flush(*renderer);
        draw_maneuver_icon(b, cx + 26, cy + 44, 26, items[i].t, items[i].d, items[i].deg);
        b.flush(*renderer);
        text.draw(FontSize::xs, items[i].label, cx - 36, cy + 36, Align::left, colors::txt);
    }
    save_png(path);
    LOG_INFO(logger, "icon sheet: {}", path);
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
    if(opts.headless) {
        // reproducible runs: name the shot by the simulation time instead
        std::snprintf(name.data(), name.size(), "shot-t%05d.png", int(clock.sim_time));
    }
    // several shots within the same second get a -N suffix instead of overwriting
    const auto base = (dir.empty() ? std::string(".") : dir) + "/" + std::string(name.data(), std::strlen(name.data()) - 4);
    auto       path = base + ".png";
    for(auto n = 1; std::filesystem::exists(path); n += 1) {
        path = base + "-" + std::to_string(n) + ".png";
    }
    save_png(path);
    LOG_INFO(logger, "screenshot: {}", path);
}

auto App::record_frame() -> void {
    auto name = std::array<char, 64>();
    std::snprintf(name.data(), name.size(), "/frame-%06ld.png", record_no);
    save_png(opts.record_dir + name.data());
    record_no += 1;
    last_recorded = frame_no;
}

auto App::step(const double real_dt) -> void {
    real_time += real_dt;
    const auto now = clock.sim_time;
    dispatch_script(clock.sched_time); // schedule time, so a scripted resume is never stranded
    poll_router();

    gnss.paused = clock.paused;
    last_fix    = gnss.sample(now);

    auto       events = std::vector<GuidanceEvent>();
    const auto track  = tracker.update(last_fix, now, events);
    for(const auto& e : events) {
        log_guidance(e);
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
            LOG_INFO(logger, "reroute from {:.5f},{:.5f} heading {:.0f}", last_fix.pos.lat, last_fix.pos.lon, last_fix.heading);
            request_route(last_fix.pos, last_fix.heading);
            rerouted_until = real_time + 2.5; // "new route" notice once it is in
            break;
        }
    }
    if(track.arrived && arrived_at < 0) {
        arrived_at = now;
        LOG_INFO(logger, "arrived at t={:.2f}", now);
    }
    // enlarge panel open / close (and switching to the next maneuver while open)
    {
        const auto open = tracker.has && track.approaching && !track.arrived && track.off_route_m <= RouteTracker::off_dist_m;
        if(open && (!was_approaching || track.next_maneuver != approach_maneuver)) {
            LOG_INFO(logger, "PANEL open maneuver=#{} dist={:.0f}m t={:.2f}", track.next_maneuver, track.dist_to_next_m, now);
        } else if(!open && was_approaching) {
            LOG_INFO(logger, "PANEL close maneuver=#{} t={:.2f}", approach_maneuver, now);
        }
        was_approaching   = open;
        approach_maneuver = track.next_maneuver;
    }
    if(drive_log_every > 0 && now >= next_drive_log) {
        next_drive_log = (std::floor(now / drive_log_every) + 1) * drive_log_every;
        LOG_INFO(logger, "DRIVE t={:.1f} speed={:.1f}km/h target={:.1f}km/h limit={:.0f}km/h next=#{} next_maneuver_dist={:.0f}m off={:.0f}m remaining={:.0f}m eta={:.0f}s{}",
                 now, last_fix.speed * 3.6, gnss.target_speed() * 3.6, gnss.limit_speed() * 3.6, track.next_maneuver, track.dist_to_next_m, track.off_route_m,
                 track.remaining_m, track.eta_s, gnss.diverted ? " diverted" : "");
    }

    along_m = track.along_m;
    {
        // on an expressway (Valhalla road class 0) the view goes wider than the
        // speed alone gives: 80 km/h -> ~22 m/px, 100+ -> 34 (§3: 20-40 m/px)
        auto        target = zoom_for_speed(last_fix.speed);
        const auto& rc     = current_route.road_class;
        if(tracker.has && track.on_route && rc.size() + 1 >= route_cum.size() && route_cum.size() >= 2) {
            const auto it = std::upper_bound(route_cum.begin(), route_cum.end(), along_m);
            const auto i  = std::min(rc.size() - 1, size_t(std::max<ptrdiff_t>(1, it - route_cum.begin()) - 1));
            if(!rc.empty() && rc[i] == 0) {
                target = std::min(34.0, target * 1.6);
            }
        }
        zoom.update(avoid_dense_band(target), real_dt);
    }
    view_heading.update(last_fix.heading, real_dt);
    if(tracker.has && track.approaching && !track.arrived) {
        if(panel_zoom_for != track.next_maneuver) {
            panel_zoom.reset(); // a new point: start at its own scale
            panel_zoom_for = track.next_maneuver;
        }
        const auto hw = track.next_maneuver < current_route.maneuvers.size() && current_route.maneuvers[track.next_maneuver].is_highway;
        panel_zoom.update(panel_mpp(track.dist_to_next_m, hw), real_dt);
    } else {
        panel_zoom_for = SIZE_MAX;
    }
    const auto ui_state = build_ui_state(track);
    {
        // ease the main map sideways when the panel opens / closes, instead of
        // jumping 120 px in one frame (every label on screen jumped with it)
        const auto target = Ui::panel_open(ui_state) && !opts.overview ? 1.0 : 0.0;
        panel_shift += (target - panel_shift) * (1 - std::exp(-real_dt / 0.12));
        if(std::fabs(target - panel_shift) < 0.002) {
            panel_shift = target;
        }
    }
    render(ui_state, track);

    if(!opts.record_dir.empty() && opts.record_every > 0 && (frame_no % opts.record_every) == 0) {
        record_frame();
    }
    if(pending_shot) {
        screenshot(opts.record_dir);
        pending_shot = false;
    }
    // --shot: one frame once the first search has finished (route or failure)
    // (after a few frames, so the map's per-frame label budget has filled in)
    if(!opts.shot.empty() && !routing && (tracker.has || !route_error.empty() || !have_dest) && ++shot_frames >= 20) {
        save_png(opts.shot);
        LOG_INFO(logger, "shot: {}", opts.shot);
        running = false;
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
        auto next_frame = SDL_GetTicksNS();
        while(running) {
            const auto t0 = SDL_GetTicksNS();
            // a search runs on the worker thread for a variable wall time;
            // headless sim time does not advance meanwhile, so runs are
            // reproducible regardless of machine load (and of ASan)
            if(!routing || SDL_GetTicksNS() - route_req_ns > 30'000'000'000ull) {
                clock.advance_fixed(opts.fps);
            }
            step(1.0 / opts.fps);
            const auto t_step = SDL_GetTicksNS();
            // no vsync here, so nothing else stops the CPU from queueing frames
            // far ahead of the GPU; the next texture upload (a new label's
            // glyphs) then waits for the whole backlog (0.5-2 s stalls seen).
            // A 1x1 readback waits for this frame, like vsync does on the HU,
            // and makes --stats include the GPU time.
            if(auto r = SDL_Rect{0, 0, 1, 1}; auto* const s = SDL_RenderReadPixels(sdl, &r)) {
                SDL_DestroySurface(s);
            }
            const auto t_end = SDL_GetTicksNS();
            update_stats(t_end - t0);
            if(opts.stats && t_end - t0 > 33'000'000ull) {
                LOG_INFO(logger, "SLOW frame {:.1f} ms: step {:.1f} (map cpu {:.1f}), gpu wait {:.1f}; main L{} {} verts, panel L{} {} verts; text cache {} (t={:.1f})",
                         (t_end - t0) / 1e6, (t_step - t0) / 1e6, prof_map_ns / 1e6, (t_end - t_step) / 1e6, prof_main_level, prof_main_verts,
                         prof_panel_level, prof_panel_verts, text.cache.size(), clock.sim_time);
            }
            if(cap_ns > 0) {
                next_frame += cap_ns;
                const auto now = SDL_GetTicksNS();
                if(next_frame > now) {
                    SDL_DelayNS(next_frame - now);
                } else if(now - next_frame > cap_ns) {
                    next_frame = now; // fell behind: don't try to catch up
                }
            }
            // cap on schedule time so a paused sim still terminates
            if(opts.max_sim_time > 0 && clock.sched_time >= opts.max_sim_time) {
                LOG_INFO(logger, "reached max_sim_time");
                running = false;
            }
            if(arrived_at >= 0 && clock.sim_time - arrived_at > 2.0) {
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
            step(dt);
            update_stats(SDL_GetTicksNS() - now);
            if(opts.max_sim_time > 0 && clock.sched_time >= opts.max_sim_time) {
                running = false;
            }
        }
    }
    // always keep the final frame in a recording (e.g. the arrival screen)
    if(!opts.record_dir.empty() && frame_no > 0 && last_recorded != frame_no - 1) {
        record_frame();
    }
    LOG_INFO(logger, "run finished at sim t={:.2f}, {} frames", clock.sim_time, frame_no);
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
