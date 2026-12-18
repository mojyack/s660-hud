#include "nav-screen.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <format>

#include <coop/promise.hpp>
#include <coop/single-event.hpp>
#include <coop/thread.hpp>

#include "../core/colors.hpp"
#include "../core/idle-io.hpp"
#include "../core/log.hpp"
#include "../core/time.hpp"
#include "map/renderer.hpp"

namespace {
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

// UTC seconds since the epoch -> local (TZ, /etc/localtime) seconds of the day
auto local_sod(const double utc) -> double {
    const auto t   = std::time_t(std::floor(utc));
    auto       tmv = std::tm{};
    localtime_r(&t, &tmv);
    return tmv.tm_hour * 3600.0 + tmv.tm_min * 60.0 + tmv.tm_sec + (utc - double(t));
}

// enlarge panel scale: fit the car and the point (the point sits ~88 px above
// the bottom of the panel map), within a range per road type
auto panel_mpp(const double dist_m, const bool highway) -> double {
    return highway ? std::clamp(dist_m / 76.0, 3.0, 13.0) : std::clamp(dist_m / 76.0, 1.3, 4.0);
}
} // namespace

auto NavScreen::init(const Options& o, const SimClock& c, Renderer& r, TextCache& t, Sound& s) -> bool {
    opts     = &o;
    clock    = &c;
    renderer = &r;
    text     = &t;
    sound    = &s;

    // ETA clock: the GNSS time (update()), unknown (-1) until then. Never the
    // system clock: the Zero 2W has no RTC and car mode no NTP (it starts at 1970).
    // headless uses a fixed 12:00 so recordings are reproducible
    eta_base_sod = opts->headless ? 12.0 * 3600.0 : -1;

    open_map();
    {
        // Valhalla tiles: <data>/valhalla/valhalla.json (task 05). Without them
        // fall back to the stub so the rest of the app still runs.
        const auto cfg = (std::filesystem::path(opts->data_dir) / "valhalla" / "valhalla.json").string();
        if(std::filesystem::exists(cfg)) {
            LOG_INFO(logger, "router: valhalla ({})", cfg);
            router        = std::make_unique<ModuleRouter>(cfg);
            detour_router = std::make_unique<ModuleRouter>(cfg);
        } else {
            LOG_WARN(logger, "router: {} not found, using the stub router (build tiles with valhalla/build-tiles.sh)", cfg);
            router        = std::make_unique<StubRouter>();
            detour_router = std::make_unique<StubRouter>();
        }
    }

    if(!opts->gnss.empty()) {
        real_gnss = std::make_unique<NmeaGnss>();
        if(!real_gnss->start(opts->gnss, opts->gnss_baud, opts->gnss_log)) {
            real_gnss.reset(); // logged; the dummy GNSS stays
        }
    }
    // somewhere in Shikoku until a fix (or POST /debug/position) says otherwise
    place({34.0, 133.5});
    if(!opts->enforcement.empty()) {
        enf_loader = std::thread([this, path = opts->enforcement] {
            idle_io();
            const auto t0  = ticks_ns();
            auto       db  = std::make_unique<EnfDb>();
            auto       err = std::string();
            if(db->load(path, err)) {
                LOG_INFO(logger, "enforcement: {} points from {} ({} ms)", db->points.size(), path, (ticks_ns() - t0) / 1'000'000);
                enf_db = std::move(db);
            } else {
                LOG_WARN(logger, "enforcement: {}; disabled", err);
            }
            enf_loaded.store(true, std::memory_order_release);
        });
    }
    return true;
}

// map file: $NAV_MAP, else <data>/map/japan.nmap, else the first *.nmap in
// <data>/map. Falls back to the placeholder grid when none can be opened.
auto NavScreen::open_map() -> void {
    namespace fs = std::filesystem;
    auto path    = std::string();
    if(const auto* const env = std::getenv("NAV_MAP"); env != nullptr && env[0] != '\0') {
        path = env;
    } else {
        const auto dir = fs::path(opts->data_dir) / "map";
        path           = (dir / "japan.nmap").string();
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
        tiles->text   = text;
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

auto NavScreen::request_route(const LatLon from, const std::optional<double> heading) -> void {
    if(!have_dest) {
        return;
    }
    // the real GNSS without a fix (before the first one, or dead reckoning ran
    // out) stands at a guessed position: search from the next fix instead
    if(real_gnss && !last_fix.valid) {
        req_id += 1; // drops a search still running
        pending_req.reset();
        routing = false;
        if(!wait_fix) {
            LOG_INFO(logger, "route request held until a GNSS fix");
        }
        wait_fix = true;
        return;
    }
    wait_fix = false;
    req_id += 1;
    pending_req = RouteRequest{from, dest, options, heading, req_id}; // supersedes a not-yet-started one
    route_requested.notify();
    routing      = true;
    route_req_ns = ticks_ns();
    LOG_INFO(logger, "route request #{}: toll={} wind={} wide={}{}", req_id, options.use_tolls, options.winding, options.wide,
             heading ? std::format(" heading={:.0f}", *heading) : std::string());
}

auto NavScreen::preload_router() -> void {
    if(const auto mr = dynamic_cast<const ModuleRouter*>(router.get()); mr != nullptr) {
        ModuleRouter::preload();
        if(const auto* const env = std::getenv("NAV_MATCH"); env == nullptr || env[0] != '0') { // NAV_MATCH=0: raw fixes
            matcher.start(mr->config);
        }
    }
}

// one search at a time on router_thread; only the newest request is solved,
// and a result is dropped if a newer request came in while it ran
auto NavScreen::router_task() -> coop::Async<void> {
    while(!stopping) {
        if(!pending_req) {
            co_await route_requested;
            continue;
        }
        const auto req   = *std::exchange(pending_req, std::nullopt);
        auto       route = co_await router_thread.run([this, &req] { return router->solve(req); });
        if(req.id == req_id) {
            apply_route(std::move(route));
        }
    }
}

auto NavScreen::apply_route(Route route) -> void {
    routing = false;
    if(!route.error.empty() || route.empty()) {
        // keep driving the previous route (if any); just tell the user
        route_error    = route.error.empty() ? std::string("empty route") : route.error;
        route_error_at = real_time;
        LOG_WARN(logger, "route #{} failed: {}", route.id, route_error);
        tell_search_failed();
        return;
    }
    reroute_in = search_why == SearchWhy::reroute;
    route_error.clear();
    LOG_INFO(logger, "route ready: {:.1f} km, {:.0f} s, {} maneuvers", route.length_m / 1000.0, route.duration_s, route.maneuvers.size());
    drop_route();
    route_fade.snap(0);
    current_route = std::move(route);
    route_cum     = geo::cumulative_lengths(current_route.shape);
    along_m       = 0;
    gnss.set_route(current_route);
    tracker.set_route(current_route);
    arrived_at = -1;
}

auto NavScreen::stop() -> void {
    if(enf_loader.joinable()) {
        enf_loader.join();
    }
    matcher.stop();
    stopping = true;
    route_requested.notify(); // router_task finishes (after an in-flight search)
}

auto NavScreen::waiting_for_route() const -> bool {
    return routing && ticks_ns() - route_req_ns <= 30'000'000'000ull;
}

// H / T / W / I / D; false for keys that are not the nav screen's
// re-search from where we are: keep the direction of travel once moving
auto NavScreen::moving_heading() -> std::optional<double> {
    if(tracker.has) {
        LOG_INFO(logger, "REROUTE reason=options t={:.2f}", clock->sim_time);
    }
    if(last_fix.valid && last_fix.speed > 1.0 && tracker.has) {
        return last_fix.heading;
    }
    return std::nullopt;
}

auto NavScreen::place(const LatLon p) -> void {
    if(have_dest) {
        cancel_route();
    }
    gnss.place(p);
    if(real_gnss) {
        real_gnss->place(p);
    }
    last_fix.pos = p;
    match_e = match_n = match_te = match_tn = 0;
    LOG_INFO(logger, "placed at {:.6f},{:.6f}", p.lat, p.lon);
}

auto NavScreen::set_dest(const LatLon to) -> void {
    user_search();
    dest      = to;
    have_dest = true;
    tracker.pace.reset(); // a new trip: measure the pace again
    route_error.clear();
    request_route(last_fix.pos, moving_heading());
}

auto NavScreen::reroute() -> void {
    user_search();
    route_error.clear();
    request_route(last_fix.pos, moving_heading());
}

auto NavScreen::cancel_route() -> void {
    user_search();
    have_dest = false;
    routing   = false;
    wait_fix  = false;
    req_id += 1; // drops a search still running
    pending_req.reset();
    route_error.clear();
    drop_route();
    current_route = Route{};
    dest_name.clear();
    route_cum.clear();
    tracker.clear();
    gnss.set_route(current_route); // the dummy car stops where it is
    arrived_at = -1;
    LOG_INFO(logger, "route cancelled");
}

auto NavScreen::drop_route() -> void {
    if(!tracker.has) {
        return;
    }
    old_route = std::move(current_route);
    old_cum   = std::move(route_cum);
    old_along = along_m;
    old_fade.snap(1);
}

// a failed search with a route still guided (a reroute) keeps guiding it: the
// HU's auto screen and the phone stay on the guidance (the HU notice shows the error)
auto NavScreen::route_state() const -> RouteState {
    return !have_dest    ? RouteState::none
           : wait_fix    ? RouteState::positioning
           : routing     ? RouteState::searching
           : tracker.has ? RouteState::guiding
                         : RouteState::error;
}

// H / T / W / I / D; false for keys that are not the nav screen's
auto NavScreen::handle_key(const std::string& key) -> bool {
    if(key == "H") {
        north_up = !north_up;
        LOG_INFO(logger, "key H: {}", north_up ? "north-up" : "heading-up");
    } else if(key == "T" || key == "W" || key == "I") {
        const auto [flag, name] = key == "T"   ? std::pair{&options.use_tolls, "use_tolls"}
                                  : key == "W" ? std::pair{&options.winding, "winding"}
                                               : std::pair{&options.wide, "wide"};
        *flag                   = !*flag;
        LOG_INFO(logger, "key {}: {}={}", key, name, *flag);
        request_route(last_fix.pos, moving_heading());
    } else if(key == "D") {
        deviate();
    } else {
        return false;
    }
    return true;
}

// D key: miss the next turn. A detour (the road straight on, task 06) is asked
// from a second router synchronously; DummyGnss splices it into its path, and
// RouteTracker then sees us leave the route and requests a reroute.
auto NavScreen::deviate() -> void {
    if(!tracker.has || current_route.empty() || detour_router == nullptr) {
        LOG_WARN(logger, "key D: no route to leave");
        return;
    }
    if(gnss.diverted) {
        LOG_WARN(logger, "key D: already leaving the route");
        return;
    }
    const auto t0   = ticks_ns();
    auto       plan = plan_detour(*detour_router, current_route, gnss.along, last_fix.speed, options);
    const auto sec  = (ticks_ns() - t0) / 1e9;
    if(!plan) {
        LOG_WARN(logger, "key D: no turn ahead to miss");
        return;
    }
    const auto& m = current_route.maneuvers[plan->maneuver];
    LOG_INFO(logger, "DEVIATE maneuver=#{} type={}/{} how={} dist={:.0f}m detour={:.0f}m planned in {:.3f}s t={:.2f}", plan->maneuver,
             maneuver_type_name(m.type), turn_dir_name(m.dir), plan->how, plan->dist_ahead_m,
             geo::polyline_length_m(plan->detour.shape), sec, clock->sim_time);
    gnss.divert(plan->detour);
}

auto NavScreen::log_guidance(const GuidanceEvent& e) -> void {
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
        LOG_INFO(logger, "REROUTE reason={} t={:.2f} off={:.0f}m", track.joining ? "road" : "offroute", e.time, e.dist_m);
        break;
    case GuidanceKind::research:
        LOG_INFO(logger, "REROUTE reason=research t={:.2f} off={:.0f}m", e.time, e.dist_m);
        break;
    }
}

// off the nav screen, a toast for each prenotice / imminent (docs/nav.md §6):
// the arrow, "300m 先 左折" / "まもなく 左折", and the names the panel shows;
// none for the destination (its arrival has its own)
auto NavScreen::toast_guidance(const GuidanceEvent& e) -> void {
    const auto& ms = current_route.maneuvers;
    if(!guide_toasts || toasts == nullptr || e.maneuver_index >= ms.size() || ms[e.maneuver_index].type == ManeuverType::destination) {
        return;
    }
    const auto& m      = ms[e.maneuver_index];
    const auto  phrase = maneuver_phrase(m.type, m.dir);
    auto        title  = e.kind == GuidanceKind::prenotice ? std::format("{} 先 {}", fmt_distance(e.dist_m), phrase) : "まもなく " + phrase;
    // the junction or the road, then the direction
    const auto& junction = junction_for(e.maneuver_index);
    const auto  road     = !m.road_name.empty() ? m.road_name : m.road_ref;
    const auto  toward   = m.toward.empty() || m.toward == m.road_ref ? std::string() : m.toward + " 方面";
    const auto  first    = junction.empty() ? road : junction;
    const auto  second   = !toward.empty() ? toward : junction.empty() ? std::string()
                                                                       : road;
    auto        sub      = first.empty() || second.empty() ? first + second : first + " · " + second;
    toasts->dismiss(guide_toast);
    guide_toast = toasts->show(Toast{.title  = std::move(title),
                                     .sub    = std::move(sub),
                                     .accent = colors::green,
                                     .paint  = [type = m.type, dir = m.dir, deg = m.turn_degree](GeomBatch& b, const float cx, const float cy, const float size) {
                                         // its ink fills only ~3/4 of its box and sits low
                                         // (about -30 .. +46 of its 100 units): centred on the ink
                                         const auto box = size * 1.25f;
                                         draw_maneuver_icon(b, cx, cy - box * 0.08f, box, type, dir, deg);
                                     }});
}

// a search the user asked for (a destination, a re-search, the end): no reroute is out any more
auto NavScreen::user_search() -> void {
    search_why     = SearchWhy::user;
    reroute_in     = false;
    reroute_failed = false;
    if(toasts != nullptr) {
        toasts->dismiss(std::exchange(reroute_toast, 0));
    }
}

// a search failed: Se::no_route, and off the nav screen a toast (the nav shows its
// notice). A reroute's failure is told once: its retries (route-tracker.hpp) stay quiet
auto NavScreen::tell_search_failed() -> void {
    const auto why = search_why;
    if(toasts != nullptr) {
        toasts->dismiss(std::exchange(reroute_toast, 0));
    }
    if(why == SearchWhy::quiet || (why == SearchWhy::reroute && reroute_failed)) {
        return;
    }
    reroute_failed = why == SearchWhy::reroute;
    sound->play(Se::no_route, clock->sim_time);
    if(toasts != nullptr && guide_toasts) {
        auto sub      = why == SearchWhy::reroute ? std::string("前のルートのまま案内します") : dest_name;
        reroute_toast = toasts->show({"経路が見つかりません", std::move(sub), LineIcon::alert, colors::orange, 8});
    }
}

// a reroute's route is in and tracked: Se::reroute, and off the nav screen the
// "searching" toast gives way to the new route's (remaining, arrival and its change)
auto NavScreen::tell_reroute() -> void {
    if(!reroute_in || !tracker.has) {
        return;
    }
    reroute_in     = false;
    reroute_failed = false;
    sound->play(Se::reroute, clock->sim_time);
    if(toasts == nullptr) {
        return;
    }
    toasts->dismiss(std::exchange(reroute_toast, 0));
    if(!guide_toasts) {
        return;
    }
    auto       sub = std::format("残り {}", fmt_distance(track.remaining_m));
    const auto eta = track.eta_s >= 0 && eta_base_sod >= 0 ? eta_base_sod + clock->sim_time + track.eta_s : -1.0;
    if(eta >= 0) {
        sub += std::format(" · {} 着", fmt_clock(eta));
        if(eta_before >= 0) {
            const auto d = int(std::lround((eta - eta_before) / 60));
            sub += d == 0 ? std::string("（±0 分）") : std::format("（{:+} 分）", d);
        }
    }
    reroute_toast = toasts->show({"新しいルートで案内します", std::move(sub), LineIcon::location, colors::green, 6});
}

auto NavScreen::junction_for(const size_t maneuver) -> const std::string& {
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

auto NavScreen::build_ui_state(const TrackState& track) -> UiState {
    auto s        = UiState{};
    s.has_route   = tracker.has;
    s.routing     = routing;
    s.positioning = wait_fix;
    if(!route_error.empty() && real_time - route_error_at < 6.0) {
        s.error = route_error;
    }
    s.north_up   = north_up;
    s.dest_name  = dest_name;
    s.paused     = clock->paused;
    s.speed_mult = clock->speed();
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
        s.joining   = track.joining && !track.arrived;
        s.off_route = (!track.on_route || track.off_route_m > RouteTracker::off_dist_m) && !track.arrived && !s.joining;
        if(s.off_route || s.joining) {
            s.approaching = false;
        }
        s.rerouted       = !s.rerouting && !s.off_route && !s.joining && real_time < rerouted_until;
        s.dist_to_next_m = track.dist_to_next_m;
        s.remaining_m    = track.remaining_m;
        s.eta_clock_sec  = track.eta_s >= 0 && eta_base_sod >= 0 ? eta_base_sod + clock->sim_time + track.eta_s : -1;
        if(track.next_maneuver < current_route.maneuvers.size()) {
            const auto& m      = current_route.maneuvers[track.next_maneuver];
            s.route_id         = current_route.id;
            s.next_index       = track.next_maneuver;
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
// the bottom of `rect`); always heading-up whatever the main map's setting:
// the approach (the last ~30 m before the point) points up, so the big arrow
// (relative to the approach) matches the map
auto NavScreen::panel_view(const size_t maneuver, const FRect rect) const -> std::optional<MapView> {
    const auto& m = current_route.maneuvers;
    if(maneuver >= m.size() || current_route.shape.empty() || route_cum.size() != current_route.shape.size()) {
        return std::nullopt;
    }
    const auto idx      = std::min(m[maneuver].shape_index, current_route.shape.size() - 1);
    const auto pt       = current_route.shape[idx];
    const auto before   = geo::point_at(current_route.shape, route_cum, route_cum[idx] - 30.0);
    const auto approach = geo::distance_m(before, pt) > 1.0 ? geo::bearing_deg(before, pt) : last_fix.heading;
    auto       pv       = MapView{pt, approach, panel_zoom.current(), false};
    pv.anchor_x         = rect.x + rect.w / 2;
    pv.anchor_y         = rect.y + rect.h - 88;
    return pv;
}

// which top corner of the panel map the big arrow goes in (-1 left, +1
// right, 0 = no preference): the one the route covers less. The route is
// sampled every ~3 px from the car (or 120 px before the point) to 250 px past
// the point, so both the approach and the way out stay visible.
auto NavScreen::panel_box_side(const UiState& s, const size_t maneuver) const -> int {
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
    const auto in     = [](const FRect& r, const FPoint p) {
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

auto NavScreen::draw_routes(const MapView& view, const bool emphasis) -> void {
    if(old_fade.t > 0) {
        draw_route(view, canvas_w, canvas_h, emphasis, old_route, old_cum, old_along, old_fade.value());
    }
    if(tracker.has) {
        draw_route(view, canvas_w, canvas_h, emphasis, current_route, route_cum, along_m, route_fade.value());
    }
}

auto NavScreen::draw_route(const MapView& view, const int w, const int h, const bool emphasis, const Route& route,
                           const std::vector<double>& route_cum, const double along_m, const float grow) -> void {
    const auto& shape = route.shape;
    if(shape.size() < 2 || route_cum.size() != shape.size()) {
        return;
    }
    project_route(view, shape);
    // cull segments entirely off one side of the canvas (routes can have
    // thousands of points; only a few dozen are on screen)
    constexpr auto mg  = 16.f;
    const auto     off = [&](const FPoint a, const FPoint b) {
        return (a.x < -mg && b.x < -mg) || (a.y < -mg && b.y < -mg) ||
               (a.x > w + mg && b.x > w + mg) || (a.y > h + mg && b.y > h + mg);
    };
    // casing (2 px each side) under everything, then the fill: the part
    // already driven greyed out, the rest in the route colour
    const auto wfill = (emphasis ? 8.f : 6.f) * grow;
    const auto ahead = emphasis ? colors::route_hi : colors::route;
    for(const auto pass : {0, 1}) {
        const auto wd = pass == 0 ? wfill + 4 * grow : wfill;
        // a segment with a round join at its start
        const auto seg = [&](const FPoint a, const FPoint b, const Color c) {
            geom.line(a, b, wd, c);
            geom.disc(a, wd / 2, c, 10);
        };
        for(auto i = size_t(1); i < route_px.size(); i += 1) {
            auto a = route_px[i - 1];
            auto b = route_px[i];
            if(off(a, b)) {
                continue;
            }
            const auto c0 = route_cum[i - 1];
            const auto c1 = route_cum[i];
            if(pass == 0) {
                seg(a, b, colors::route_casing);
            } else if(c1 <= along_m) {
                seg(a, b, colors::route_passed);
            } else if(c0 >= along_m) {
                seg(a, b, ahead);
            } else {
                const auto t = float((along_m - c0) / std::max(1e-6, c1 - c0));
                const auto m = FPoint{a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t};
                seg(a, m, colors::route_passed);
                seg(m, b, ahead);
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
        geom.disc(d, 8 * grow, colors::bg1);
        geom.disc(d, 6 * grow, colors::txt);
        geom.disc(d, 4 * grow, colors::red);
        geom.flush(*renderer);
    }
}

auto NavScreen::project_route(const MapView& view, const std::vector<LatLon>& shape) -> void {
    route_px.clear();
    for(const auto& p : shape) {
        route_px.push_back(map->project(view, canvas_w, canvas_h, p));
    }
}

// keep map labels off the route line and the car marker
auto NavScreen::set_label_keepout(const MapView& view, std::vector<FRect> mask, const float route_hw) -> void {
    if(tile_map == nullptr) {
        return;
    }
    const auto car = map->project(view, canvas_w, canvas_h, last_fix.pos);
    mask.push_back(FRect{car.x - 16, car.y - 16, 32, 32});
    tile_map->mask = mask;
    route_px.clear();
    if(tracker.has) {
        project_route(view, current_route.shape);
    }
    tile_map->avoid    = route_px;
    tile_map->avoid_hw = route_hw;
}

// the maneuver point in the enlarged view: a white ring on the route
auto NavScreen::draw_maneuver_point(const MapView& view, const size_t maneuver) -> void {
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
auto offset_polygon(const std::array<FPoint, 4>& p, const float d) -> std::array<FPoint, 4> {
    auto area = 0.f;
    for(auto i = size_t(0); i < p.size(); i += 1) {
        const auto& a = p[i];
        const auto& b = p[(i + 1) % p.size()];
        area += a.x * b.y - b.x * a.y;
    }
    // area > 0: clockwise on screen (y down), where (dy, -dx) points inward
    const auto sgn = area > 0 ? 1.f : -1.f;
    // outward normal of edge i (p[i] -> p[i+1])
    const auto normal = [&](const size_t i) {
        const auto& a  = p[i];
        const auto& b  = p[(i + 1) % p.size()];
        const auto  dx = b.x - a.x;
        const auto  dy = b.y - a.y;
        const auto  l  = std::sqrt(dx * dx + dy * dy);
        return FPoint{sgn * dy / l, -sgn * dx / l};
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

auto NavScreen::draw_car(const FPoint at, const double rot_deg) -> void {
    const auto ang = rot_deg * geo::deg2rad;
    const auto ca  = float(std::cos(ang));
    const auto sa  = float(std::sin(ang));
    const auto rot = [&](const FPoint q) {
        return FPoint{at.x + q.x * ca - q.y * sa, at.y + q.x * sa + q.y * ca};
    };
    const auto layer = [&](const std::array<FPoint, 4>& q, const Color c) {
        geom.tri(rot(q[0]), rot(q[1]), rot(q[2]), c);
        geom.tri(rot(q[0]), rot(q[2]), rot(q[3]), c);
    };
    // chevron (tip, right wing, notch, left wing), centred on the position;
    // dark rim + 2.5 px white border, so it stands out on the route as on the map.
    // The fill is folded along the tip-notch ridge: lit left half, shaded right.
    constexpr auto shape = std::array<FPoint, 4>{{{0, -12}, {9.5f, 10}, {0, 5}, {-9.5f, 10}}};
    layer(offset_polygon(shape, 4.5f), colors::bg1);
    layer(offset_polygon(shape, 2.5f), colors::txt);
    geom.tri(rot(shape[0]), rot(shape[2]), rot(shape[3]), colors::car_lit);
    geom.tri(rot(shape[0]), rot(shape[1]), rot(shape[2]), colors::car_shade);
    geom.flush(*renderer);
}

// destination marker (on arrival): a pin whose point is on the destination
auto NavScreen::draw_dest_pin(const FPoint at) -> void {
    const auto head = FPoint{at.x, at.y - 20};
    geom.tri({head.x - 8.5f, head.y + 3}, {head.x + 8.5f, head.y + 3}, at, colors::bg1);
    geom.disc(head, 11, colors::bg1, 24);
    geom.tri({head.x - 6.5f, head.y + 3}, {head.x + 6.5f, head.y + 3}, {at.x, at.y - 2}, colors::green);
    geom.disc(head, 9, colors::green, 24);
    geom.disc(head, 3.5f, colors::bg1, 16);
    geom.flush(*renderer);
}

auto NavScreen::push_rcn(const double yaw_dps, const double speed_kmh) -> void {
    if(real_gnss) {
        real_gnss->push_rcn(yaw_dps, speed_kmh);
    }
}

// one frame of the drive (sim time from the clock, easing on real frame time):
// position, guidance events + SE, zoom / heading / panel easing, UI state
auto NavScreen::update(const double real_dt) -> void {
    real_time += real_dt;
    if(tile_map != nullptr) {
        tile_map->label_dt = float(real_dt);
    }
    const auto now = clock->sim_time;
    gnss.paused    = clock->paused;
    last_fix       = real_gnss ? real_gnss->sample(now) : gnss.sample(now);
    if(real_gnss && !opts->headless && !eta_base_gnss) {
        if(const auto utc = real_gnss->utc_now()) {
            const auto base = local_sod(*utc) - now;
            eta_base_sod    = base - std::floor(base / 86400) * 86400; // [0, 86400): fmt_clock takes <0 as unknown
            eta_base_gnss   = true;
            LOG_INFO(logger, "clock: from GNSS, now {}", fmt_clock(local_sod(*utc)));
        }
    }
    // the enforcement points asked last frame are measured along the road with the match
    enf_targets.n       = 0;
    enf_targets.limit_m = enf_road.limit_m;
    if(enf_ready && enf_db != nullptr) {
        for(auto i = size_t(0); i < enf_road.n_ask && i < enf_targets.v.size(); i += 1) {
            enf_targets.v[i] = {enf_road.ask[i], enf_db->points[enf_road.ask[i]].pos};
            enf_targets.n    = i + 1;
        }
    }
    matcher.post(last_fix, enf_targets);
    if(auto m = matcher.take()) {
        match = std::move(*m);
        if(match.valid) {
            enf_road.at      = match.pos;
            enf_road.n_known = std::min(match.n_targets, enf_road.known.size());
            for(auto i = size_t(0); i < enf_road.n_known; i += 1) {
                const auto& t     = match.targets[i];
                enf_road.known[i] = {t.id, t.road_m, t.bearing};
            }
        } else {
            enf_road.n_known = 0;
        }
    }

    // on a mapped road (the joining's B, route-tracker.hpp): the match of a recent fix is close
    tracker.on_road = match.valid && match.dist_m <= RouteTracker::join_m && std::abs(match.time - last_fix.time) <= 2.0;
    // the tracker works on the raw fix (its own route snap)
    auto events = std::vector<GuidanceEvent>();
    track       = tracker.update(last_fix, now, events);

    // where the car is drawn (and the map / phone / searches see it): on the
    // route while following it, else on the matched road, else the raw fix
    {
        if(tracker.has && !track.joining && track.off_route_m <= RouteTracker::off_dist_m) {
            std::tie(match_te, match_tn) = geo::delta_en(track.snapped, last_fix.pos);
        } else if(match.valid && match.dist_m <= 60) {
            std::tie(match_te, match_tn) = geo::delta_en(match.pos, match.fix_pos);
        } else {
            match_tn = match_te = 0;
        }
        match_e      = approach(match_e, match_te, real_dt, 0.3);
        match_n      = approach(match_n, match_tn, real_dt, 0.3);
        last_fix.pos = geo::shift_en(last_fix.pos, match_e, match_n);
    }
    // the held search, from the first fix (keeping its direction once moving)
    if(wait_fix && last_fix.valid) {
        LOG_INFO(logger, "gnss fix at {:.5f},{:.5f}: the held route request goes", last_fix.pos.lat, last_fix.pos.lon);
        request_route(last_fix.pos, last_fix.speed > 1.0 ? std::optional(last_fix.heading) : std::nullopt);
    }
    for(const auto& e : events) {
        log_guidance(e);
        switch(e.kind) {
        case GuidanceKind::prenotice:
            sound->play(Se::prenotice, now);
            toast_guidance(e);
            break;
        case GuidanceKind::imminent:
            sound->play(Se::imminent, now);
            toast_guidance(e);
            break;
        case GuidanceKind::pass:
            sound->play(Se::pass, now);
            break;
        case GuidanceKind::arrive:
            sound->play(Se::arrive, now);
            if(toasts != nullptr && guide_toasts) { // the nav shows the pin
                const auto name = dest_name.empty() ? std::string("目的地") : dest_name;
                if(eta_base_sod >= 0) {
                    const auto now_sod = eta_base_sod + clock->sim_time;
                    const auto hm      = std::format("{}:{:02d}", int(now_sod / 3600) % 24, int(now_sod / 60) % 60);
                    toasts->show({"到着しました", name + " · " + hm + " 着", LineIcon::check, colors::green, 8});
                } else {
                    toasts->show({"到着しました", name, LineIcon::check, colors::green, 8}); // the time is unknown
                }
            }
            break;
        case GuidanceKind::reroute:
            // the sound waits for the result (tell_reroute / tell_search_failed)
            LOG_INFO(logger, "reroute from {:.5f},{:.5f} heading {:.0f}", last_fix.pos.lat, last_fix.pos.lon, last_fix.heading);
            search_why = SearchWhy::reroute;
            reroute_in = false;
            request_route(last_fix.pos, last_fix.heading);
            rerouted_until = real_time + 2.5; // "new route" notice once it is in
            if(!reroute_failed) {
                eta_before = ui_state.eta_clock_sec;
                if(toasts != nullptr && guide_toasts) {
                    toasts->dismiss(reroute_toast);
                    reroute_toast = toasts->show({"ルートを外れました", "再探索中…", LineIcon::alert, colors::orange, 30});
                }
            }
            break;
        case GuidanceKind::research:
            // off the roads, far from the last search: quietly (the notice stays)
            search_why = SearchWhy::quiet;
            reroute_in = false;
            LOG_INFO(logger, "research from {:.5f},{:.5f} heading {:.0f}", last_fix.pos.lat, last_fix.pos.lon, last_fix.heading);
            request_route(last_fix.pos, last_fix.heading);
            break;
        }
    }
    tell_reroute();
    if(track.arrived && arrived_at < 0) {
        arrived_at = now;
        LOG_INFO(logger, "arrived at t={:.2f}", now);
    }
    // on a screen, the guidance ends a while after arrival (the HU's auto
    // screen goes back to the HUD); headless runs stop 2 s after it anyway
    if(arrived_at >= 0 && !opts->headless && now - arrived_at > 10.0) {
        cancel_route();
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
        // the phone's zoom step shifts the automatic scale (+ = more detail)
        zoom.update(target * std::pow(zoom_step_factor, -zoom_step), real_dt);
    }
    view_heading.update(last_fix.heading, real_dt);
    north_anim.step(north_up, real_dt);
    if(tracker.has && track.approaching && !track.arrived) {
        if(ui.panel.t == 0) {
            panel_zoom.reset(); // opening: start at the point's own scale (the next point eases to its own)
        }
        const auto hw = track.next_maneuver < current_route.maneuvers.size() && current_route.maneuvers[track.next_maneuver].is_highway;
        panel_zoom.update(panel_mpp(track.dist_to_next_m, hw), real_dt);
    }
    ui_state = build_ui_state(track);
    update_enforcement(now, real_dt);
    ui.update(ui_state, real_dt); // panel slide (moves the main map too), notices, ...
    route_fade.step(true, real_dt);
    old_fade.step(false, real_dt);
    pin.step(ui_state.arrived, real_dt);
}

auto NavScreen::render() -> void {
    renderer->clear(colors::bg1);

    const auto shift = ui.panel.value(); // enlarge panel slide 0..1
    const auto panel = ui.panel.t > 0;

    // main map: follows the vehicle. Heading-up: eased heading, car low on
    // the screen (more road ahead); north-up: car in the middle of the map
    // area. Switching between them rotates and moves the car over 0.3 s.
    // While the panel is open the car moves to the right half's centre.
    const auto nk    = north_anim.value();
    auto       view  = MapView{last_fix.pos, view_heading.deg + geo::angle_diff_deg(view_heading.deg, 0.0) * nk, zoom.current(), false};
    const auto map_h = canvas_h - Ui::band_h;
    view.anchor_x    = float(canvas_w * (0.5 + 0.25 * shift));
    view.anchor_y    = map_h * 0.74f + ((Ui::status_h + map_h) / 2 - map_h * 0.74f) * nk;
    set_label_keepout(view, ui.chrome_rects(canvas_w, canvas_h), 5);
    if(tile_map != nullptr) {
        tile_map->slot = 0;
    }
    // with the panel open only the part right of it is visible: clip to it,
    // so the map culls the hidden part (half the vertices when open)
    const auto px         = int(canvas_w / 2 * shift);
    const auto right_part = Rect{px, 0, canvas_w - px, canvas_h};
    if(panel) {
        renderer->clip(&right_part);
    }
    auto map_t0 = ticks_ns();
    map->draw(*renderer, view, canvas_w, canvas_h);
    auto map_ns      = ticks_ns() - map_t0;
    prof_main_level  = tile_map != nullptr ? tile_map->stats.level : -1;
    prof_main_verts  = tile_map != nullptr ? tile_map->stats.verts : 0;
    prof_panel_level = -1;
    prof_panel_verts = 0;
    draw_routes(view, false);
    draw_enf_icons(view);
    if(pin.t > 0) {
        // drops onto the destination with a small bounce; fades when guidance ends
        auto p = map->project(view, canvas_w, canvas_h, dest);
        if(ui_state.arrived) {
            p.y -= 30 * (1 - ease_out_back(pin.t));
            renderer->set_alpha(std::min(1.f, pin.t * 3));
        } else {
            renderer->set_alpha(pin.value());
        }
        draw_dest_pin(p);
        renderer->set_alpha(1);
    }
    // car marker: heading-up points (nearly) up, north-up rotates the marker only (§2-5).
    // it turns with the eased heading too: the fix's course steps once a second
    // (20-28 deg at a corner), and the map rotation minus the raw course showed it
    draw_car(map->project(view, canvas_w, canvas_h, last_fix.pos), geo::angle_diff_deg(view.heading_deg, view_heading.deg));
    if(panel) {
        renderer->clip(nullptr);
    }

    // enlarged view around the next maneuver point (§2-6)
    // (the point the panel shows: frozen while it closes; moving to the next
    // point it pans / turns there as the content crossfades)
    const auto draw_panel_map = [&](const FRect rect) {
        const auto& ps    = ui.panel_s;
        const auto  valid = [&](const UiState& u) { return u.route_id == current_route.id && tracker.has; };
        if(!valid(ps.cur)) {
            return;
        }
        const auto pvo = panel_view(ps.cur.next_index, rect);
        if(!pvo) {
            return;
        }
        auto       pv = *pvo;
        const auto k  = ps.k.value();
        if(k < 1 && valid(ps.prev)) {
            if(const auto pp = panel_view(ps.prev.next_index, rect)) {
                pv.center.lat  = pp->center.lat + (pv.center.lat - pp->center.lat) * k;
                pv.center.lon  = pp->center.lon + (pv.center.lon - pp->center.lon) * k;
                pv.heading_deg = pp->heading_deg + geo::angle_diff_deg(pp->heading_deg, pv.heading_deg) * k;
            }
        }
        const auto approach = pv.heading_deg;
        set_label_keepout(pv, {Ui::panel_arrow_rect(ps.cur, canvas_w, canvas_h), Ui::panel_tag_rect(ps.cur, canvas_w, canvas_h)}, 6);
        if(tile_map != nullptr) {
            tile_map->slot = 1;
        }
        map_t0 = ticks_ns();
        map->draw(*renderer, pv, canvas_w, canvas_h);
        map_ns += ticks_ns() - map_t0;
        prof_panel_level = tile_map != nullptr ? tile_map->stats.level : -1;
        prof_panel_verts = tile_map != nullptr ? tile_map->stats.verts : 0;
        draw_routes(pv, true);
        if(k < 1 && valid(ps.prev)) {
            renderer->set_alpha(1 - k);
            draw_maneuver_point(pv, ps.prev.next_index);
            renderer->set_alpha(k);
        }
        draw_maneuver_point(pv, ps.cur.next_index);
        renderer->set_alpha(1);
        draw_car(map->project(pv, canvas_w, canvas_h, last_fix.pos), geo::angle_diff_deg(approach, view_heading.deg));
    };
    ui.draw(*renderer, *text, ui_state, canvas_w, canvas_h, draw_panel_map);
    prof_map_ns = map_ns;
}

// enforcement points: match them onto a new route, pick the point to warn
// about, sound, and fill ui_state.enf (docs/enforcement.md)
auto NavScreen::update_enforcement(const double now, const double real_dt) -> void {
    if(!enf_ready && enf_loaded.load(std::memory_order_acquire)) {
        enf_loader.join();
        enf_ready = true;
    }
    enf_icons.step(enf_ready && enf_db != nullptr, real_dt);
    if(!enf_ready || enf_db == nullptr) {
        return;
    }
    if(tracker.has && (!enf_hits_valid || enf_hits_route != current_route.id)) {
        const auto t0  = ticks_ns();
        enf_hits       = enf_route_hits(*enf_db, current_route.shape, route_cum);
        enf_hits_route = current_route.id;
        enf_hits_valid = true;
        enf_warner.reset();
        auto warned = 0;
        for(const auto& h : enf_hits) {
            warned += enf_warns(enf_db->points[h.idx].kind);
        }
        LOG_INFO(logger, "enforcement: {} points on the route ({} warned), {:.1f} ms", enf_hits.size(), warned, (ticks_ns() - t0) / 1e6);
    } else if(!tracker.has) {
        enf_hits_valid = false;
    }
    const auto on_route = tracker.has && !track.arrived && !track.joining && track.off_route_m <= RouteTracker::off_dist_m;
    // off the route: along the matched road while the match is near the car (else straight lines)
    enf_road.valid = !on_route && match.valid && match.dist_m <= 60 && geo::distance_m(match.pos, last_fix.pos) <= 100;
    if(on_route) {
        enf_road.n_ask = 0;
    }
    const auto snd = on_route ? enf_warner.update_route(*enf_db, enf_hits, track.along_m, last_fix.pos, last_fix.speed)
                              : enf_warner.update_free(*enf_db, last_fix.pos, last_fix.heading, last_fix.speed, &enf_road);
    if(snd != EnfWarner::Sound::none) {
        const auto& p = enf_db->points[enf_warner.idx];
        LOG_INFO(logger, "ENF {} kind={} limit={} dist={:.0f}m speed={:.0f}km/h mode={} t={:.2f}", snd == EnfWarner::Sound::first ? "first" : "over",
                 int(p.kind), p.limit_kmh, enf_warner.dist_m, last_fix.speed * 3.6, on_route ? "route" : enf_road.valid ? "road"
                                                                                                                        : "free",
                 now);
        sound->play(snd == EnfWarner::Sound::first ? Se::enf_first : Se::enf_over, now);
        enf_beeps += 1;
    }
    auto& e = ui_state.enf;
    e.beeps = enf_beeps;
    if(enf_warner.active) {
        const auto& p = enf_db->points[enf_warner.idx];
        e.active      = true;
        e.idx         = enf_warner.idx;
        e.kind        = p.kind;
        e.limit_kmh   = p.limit_kmh;
        e.dist_m      = enf_warner.dist_m;
        e.frac        = float(std::clamp(enf_warner.dist_m / enf_warner.start_m, 0.0, 1.0));
        e.over        = enf_warner.over;
    }
}

// icons of the points on the main map: N / tunnel under the past places under
// the cameras; zoomed out (expressway scale) only the cameras, at most 60
auto NavScreen::draw_enf_icons(const MapView& view) -> void {
    if(!enf_ready || enf_db == nullptr || enf_icons.t == 0) {
        return;
    }
    constexpr auto max_icons = size_t(60);
    const auto     wide      = view.zoom_mpp > 12;
    const auto     car       = map->project(view, canvas_w, canvas_h, last_fix.pos);
    enf_vis.clear();
    enf_db->for_each_near(view.center, std::hypot(canvas_w, canvas_h) * view.zoom_mpp, [&](const uint32_t k) {
        const auto& p = enf_db->points[k];
        if(wide && p.kind != EnfKind::orbis) {
            return;
        }
        const auto q = map->project(view, canvas_w, canvas_h, p.pos);
        if(q.x < -12 || q.x > canvas_w + 12 || q.y < -12 || q.y > canvas_h + 12) {
            return;
        }
        enf_vis.push_back({q, (q.x - car.x) * (q.x - car.x) + (q.y - car.y) * (q.y - car.y), k});
    });
    if(enf_vis.empty()) {
        return;
    }
    if(enf_vis.size() > max_icons) {
        std::nth_element(enf_vis.begin(), enf_vis.begin() + max_icons, enf_vis.end(), [](const EnfVis& a, const EnfVis& b) { return a.d2 < b.d2; });
        enf_vis.resize(max_icons);
    }
    const auto rank = [&](const EnfVis& v) {
        const auto k = enf_db->points[v.idx].kind;
        return k == EnfKind::orbis ? 2 : enf_warns(k) ? 1
                                                      : 0;
    };
    std::sort(enf_vis.begin(), enf_vis.end(), [&](const EnfVis& a, const EnfVis& b) { return rank(a) < rank(b); });
    // points at (nearly) the same place show one icon
    auto n = size_t(0);
    for(auto i = size_t(0); i < enf_vis.size(); i += 1) {
        auto dup = false;
        for(auto j = size_t(0); j < n && !dup; j += 1) {
            const auto dx = enf_vis[i].at.x - enf_vis[j].at.x, dy = enf_vis[i].at.y - enf_vis[j].at.y;
            dup = rank(enf_vis[i]) == rank(enf_vis[j]) && dx * dx + dy * dy < 10 * 10;
        }
        if(!dup) {
            enf_vis[n++] = enf_vis[i];
        }
    }
    enf_vis.resize(n);
    // antialiased sprites and subpx letters at the fractional position: they
    // move smoothly with the map, and together (like the map labels)
    if(enf_sheet == 0) {
        const auto px = enf_icon_sheet();
        Renderer::upload(enf_sheet, enf_cell * enf_kinds, enf_cell, px.data(), GL_RGBA);
    }
    renderer->set_alpha(enf_icons.value());
    for(const auto& v : enf_vis) {
        const auto kind = int(enf_db->points[v.idx].kind);
        geom.sprite(v.at.x - enf_cell / 2.f, v.at.y - enf_cell / 2.f, enf_cell, enf_cell, {255, 255, 255}, float(kind - 1) / enf_kinds, 0,
                    float(kind) / enf_kinds, 1);
    }
    geom.flush(*renderer, enf_sheet, true);
    for(const auto& v : enf_vis) {
        enf_icon_letter(*text, enf_db->points[v.idx].kind, v.at.x, v.at.y, true);
    }
    renderer->set_alpha(1);
}
