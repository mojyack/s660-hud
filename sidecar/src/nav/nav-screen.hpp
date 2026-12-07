#pragma once
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <coop/generator.hpp>
#include <coop/single-event.hpp>
#include <coop/thread.hpp>

#include "../args.hpp"
#include "../core/render/renderer.hpp"
#include "../core/render/text.hpp"
#include "../core/sound.hpp"
#include "../core/toast.hpp"
#include "clock.hpp"
#include "dummy-gnss.hpp"
#include "enforcement.hpp"
#include "map-matcher.hpp"
#include "map-renderer.hpp"
#include "nav-ui.hpp"
#include "nmea-gnss.hpp"
#include "route-tracker.hpp"
#include "router.hpp"

// eases the map scale toward a target (exponential, ~1.5 s time constant, in
// log space so zooming in and out feel the same). Driven by real frame time so
// fast-forward doesn't make it jumpy.
struct SmoothZoom {
    double mpp = -1;
    double tau = 1.5;

    SmoothZoom(const double time_constant = 1.5)
        : tau(time_constant) {}

    auto reset() -> void {
        mpp = -1;
    }

    auto update(const double target, const double dt) -> void {
        if(mpp <= 0) {
            mpp = target;
            return;
        }
        mpp = std::exp(approach(std::log(mpp), std::log(target), dt, tau));
    }

    auto current() const -> double {
        return mpp > 0 ? mpp : 6.0;
    }
};

// eases the displayed map heading toward the vehicle heading (shortest way
// round), so a 90-degree turn at a junction rotates the heading-up map over a
// fraction of a second instead of snapping (§2-5). Real frame time, like SmoothZoom.
struct SmoothHeading {
    double deg  = 0;
    bool   init = false;
    double tau  = 0.35;

    auto update(const double target, const double dt) -> void {
        if(!init) {
            deg  = target;
            init = true;
            return;
        }
        deg = std::fmod(approach(deg, deg + geo::angle_diff_deg(deg, target), dt, tau) + 360.0, 360.0);
    }
};

struct TileMap;

// the route for the phone and the HU's auto screen (NavScreen::route_state)
enum class RouteState {
    none,
    positioning,
    searching,
    guiding,
    error,
};
constexpr auto route_state_names = std::array{"none", "positioning", "searching", "guiding", "error"};

// The navigation screen: the (dummy GNSS) drive, route search (Valhalla on its
// own thread), guidance with SE, and the map / enlarge panel / info band.
// Driven by App: update() then render() once per frame; sim time comes from
// App's clock.
struct NavScreen {
    // from init()
    const Options*  opts         = nullptr;
    const SimClock* clock        = nullptr;
    Renderer*       renderer     = nullptr;
    TextCache*      text         = nullptr;
    Sound*          sound        = nullptr;
    Toasts*         toasts       = nullptr; // set by App after init
    bool            guide_toasts = false;   // set by App every frame: toast the guidance (off the nav screen)

    DummyGnss                 gnss;
    std::unique_ptr<NmeaGnss> real_gnss;     // --gnss: the position comes from it (then gnss drives nothing)
    std::unique_ptr<Router>   router;        // runs on router_thread only
    coop::Thread              router_thread; // keeps searches off the render loop
    std::unique_ptr<Router>   detour_router; // D key: synchronous, main thread only (own actor)
    RouteTracker              tracker;
    MatchWorker               matcher; // online map matching (started with the router module)
    MatchResult               match;   // newest result
    // the car is drawn on the route (RouteTracker's snap) or the matched road:
    // the offset raw fix -> there (m, east / north), eased (real time) so a
    // correction or a switch between the two glides.
    // ponytail: off the route, the offset of the newest match is held until the
    // next one (>= 10 m later), so it cuts a turn by up to its size; project onto
    // the matched edges per frame if that shows
    double                       match_e = 0, match_n = 0, match_te = 0, match_tn = 0;
    Ui                           ui;
    std::unique_ptr<MapRenderer> map;
    TileMap*                     tile_map = nullptr; // == map.get() when the real tiles are open

    // routing state
    SearchOptions               options;
    Route                       current_route;
    LatLon                      dest;
    std::string                 dest_name; // from the phone ("" = unknown)
    bool                        have_dest    = false;
    bool                        routing      = false;
    bool                        wait_fix     = false; // --gnss: a search is held until the receiver has a (or DR) fix
    bool                        stopping     = false;
    uint64_t                    route_req_ns = 0; // wall time of the last request (headless waits for it, max 30 s)
    uint64_t                    req_id       = 0;
    std::optional<RouteRequest> pending_req;         // newest request not yet handed to router_thread
    coop::SingleEvent           route_requested;     // wakes router_task
    std::string                 route_error;         // last failed search (shown briefly)
    double                      route_error_at = -1; // real-time seconds when it failed
    double                      real_time      = 0;  // accumulated real frame time
    double                      rerouted_until = -1; // real time until which the "new route" notice shows
    // what the newest search is for: a reroute's result is told (sound, toast off
    // the nav screen), a quiet one's not (docs/nav-decisions.md)
    enum class SearchWhy {
        user,
        reroute,
        quiet,
    };
    SearchWhy search_why     = SearchWhy::user;
    bool      reroute_in     = false; // a reroute's route came in: told once the tracker has it
    bool      reroute_failed = false; // a reroute's failure was told: its retries stay quiet until one works
    double    eta_before     = -1;    // the arrival clock when the car left the route (s of day, -1 = unknown)
    uint64_t  reroute_toast  = 0;     // "searching", then the reroute's result

    // live state
    Fix                   last_fix;
    TrackState            track;
    UiState               ui_state;
    bool                  north_up         = false;
    int                   zoom_step        = 0;     // -2..2 from the phone: shifts the speed-based scale
    static constexpr auto zoom_step_factor = 2.0;   // per step
    double                arrived_at       = -1;    // sim time of arrival (headless stops ~2s later)
    double                eta_base_sod     = -1;    // seconds-of-day the sim clock's t=0 corresponds to, -1 = unknown
    bool                  eta_base_gnss    = false; // eta_base_sod is from the GNSS time
    SmoothZoom            zoom;
    SmoothHeading         view_heading;            // the eased heading: heading-up map rotation and the car marker
    SmoothZoom            panel_zoom{0.6};         // enlarge panel scale (eases in as the point nears)
    Anim                  north_anim = {0, 0.3f};  // heading-up -> north-up: map rotation and car height
    Anim                  pin        = {0, 0.45f}; // destination pin: drops in on arrival, fades when guidance ends
    // a new route line grows in while the previous one thins out (width, not
    // alpha: a translucent line shows its overlapping joints)
    Anim                route_fade = {0, 0.3f};
    Anim                old_fade   = {0, 0.3f};
    Route               old_route;
    std::vector<double> old_cum;
    double              old_along = 0;
    std::vector<double> route_cum;   // cumulative length of current_route.shape (m)
    double              along_m = 0; // our progress along the route (for the passed part)
    // 交差点名 for the next maneuver, looked up in the map when the route has none
    uint64_t    junction_route    = 0;
    size_t      junction_maneuver = SIZE_MAX;
    std::string junction_name;
    GeomBatch   geom; // route / car marker batch
    // guidance bookkeeping / logs (task 06)
    bool                was_approaching   = false;
    size_t              approach_maneuver = 0;
    std::vector<FPoint> route_px; // scratch: projected route

    // enforcement points (--enforcement; docs/enforcement.md). The TSV is read
    // on enf_loader; enf_db is handed over by enf_loaded (release / acquire)
    std::unique_ptr<EnfDb> enf_db;
    std::thread            enf_loader;
    std::atomic<bool>      enf_loaded = false;
    bool                   enf_ready  = false; // enf_db usable on this thread (null if loading failed)
    std::vector<EnfHit>    enf_hits;           // points on current_route
    uint64_t               enf_hits_route = 0; // the route id enf_hits belong to
    bool                   enf_hits_valid = false;
    EnfWarner              enf_warner;
    EnfRoad                enf_road;    // free mode: points measured along the matched road
    MatchTargets           enf_targets; // enf_road.ask for the matcher
    uint32_t               enf_beeps   = 0;
    uint64_t               guide_toast = 0;         // the last guidance toast (a new one replaces it)
    Anim                   enf_icons   = {0, 0.4f}; // map icons fade in once the data is read
    struct EnfVis {
        FPoint   at;
        float    d2; // squared screen distance from the car
        uint32_t idx;
    };
    std::vector<EnfVis> enf_vis;       // scratch: icons on screen
    GLuint              enf_sheet = 0; // enf_icon_sheet(), made on first use

    // last frame's map drawing (--stats)
    uint64_t prof_map_ns     = 0;
    int      prof_main_level = -1, prof_panel_level = -1;
    uint64_t prof_main_verts = 0, prof_panel_verts = 0;

    // open map and router. Returns false (and logs) on fatal error.
    auto init(const Options& opts, const SimClock& clock, Renderer& renderer, TextCache& text, Sound& sound) -> bool;
    auto update(double real_dt) -> void;
    auto push_rcn(double yaw_dps, double speed_kmh) -> void; // RCN yaw_rate (deg/s, right +), speed_meter (km/h, 0 at rest): the --gnss EKF
    auto render() -> void;
    // H / T / W / I / D; false for keys that are not the nav screen's
    auto handle_key(const std::string& key) -> bool;
    // route searches; finishes after stop()
    auto router_task() -> coop::Async<void>;
    // loads the router module in the background (after the first frame)
    // (and starts the map matcher)
    auto preload_router() -> void;
    auto stop() -> void;
    // headless holds the sim clock while a search runs (max 30 s)
    auto waiting_for_route() const -> bool;

    // from the phone API; the search conditions are applied by the next search
    auto set_dest(LatLon to) -> void;
    // move the dummy car to `p`, at rest (any route is cancelled): POST /debug/position
    auto place(LatLon p) -> void;
    auto reroute() -> void;
    auto cancel_route() -> void;
    auto route_state() const -> RouteState;

    auto moving_heading() -> std::optional<double>;
    auto open_map() -> void;
    auto request_route(LatLon from, std::optional<double> heading = std::nullopt) -> void;
    auto apply_route(Route route) -> void;
    auto deviate() -> void;
    auto log_guidance(const GuidanceEvent& e) -> void;
    auto toast_guidance(const GuidanceEvent& e) -> void;
    auto user_search() -> void;
    auto tell_search_failed() -> void;
    auto tell_reroute() -> void;
    auto junction_for(size_t maneuver) -> const std::string&;
    auto build_ui_state(const TrackState& track) -> UiState;
    auto panel_view(size_t maneuver, FRect rect) const -> std::optional<MapView>;
    auto panel_box_side(const UiState& s, size_t maneuver) const -> int;
    // `grow` 0..1 scales the line width (a route appears / goes by growing / thinning)
    auto draw_route(const MapView& view, int w, int h, bool emphasis, const Route& route, const std::vector<double>& cum, double along,
                    float grow) -> void;
    auto draw_routes(const MapView& view, bool emphasis) -> void; // current + the one going away
    auto project_route(const MapView& view, const std::vector<LatLon>& shape) -> void;
    auto set_label_keepout(const MapView& view, std::vector<FRect> mask, float route_hw) -> void;
    auto draw_maneuver_point(const MapView& view, size_t maneuver) -> void;
    auto draw_car(FPoint at, double rot_deg) -> void;
    auto draw_dest_pin(FPoint at) -> void;
    auto drop_route() -> void; // the current route starts fading out
    auto update_enforcement(double now, double real_dt) -> void;
    auto draw_enf_icons(const MapView& view) -> void;
};
