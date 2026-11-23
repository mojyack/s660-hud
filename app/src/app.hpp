#pragma once
#include <cmath>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <SDL3/SDL.h>

#include "args.hpp"
#include "clock.hpp"
#include "dummy-gnss.hpp"
#include "map-renderer.hpp"
#include "render/renderer.hpp"
#include "render/text.hpp"
#include "route-tracker.hpp"
#include "router.hpp"
#include "sound.hpp"
#include "ui.hpp"

// The application: owns the window/renderer, the simulation clock, and all the
// β1 components, and runs the main loop in either windowed (real-time) or
// headless (fixed-step, offscreen) mode. Later tasks swap the stubs
// (StubRouter, PlaceholderMap) for the real thing; the wiring here does not change.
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
        const auto k = 1.0 - std::exp(-std::max(0.0, dt) / tau);
        mpp          = std::exp(std::log(mpp) + (std::log(target) - std::log(mpp)) * k);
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
        auto d = std::fmod(target - deg, 360.0);
        if(d > 180) {
            d -= 360;
        } else if(d <= -180) {
            d += 360;
        }
        const auto k = 1.0 - std::exp(-std::max(0.0, dt) / tau);
        deg          = std::fmod(deg + d * k + 360.0, 360.0);
    }
};

struct TileMap;

struct App {
    static constexpr auto canvas_w = 480;
    static constexpr auto canvas_h = 272;

    // one-time setup. Returns false (and logs) on fatal error.
    auto init(const Options& opts) -> bool;
    // run the main loop; returns process exit code.

    auto    run() -> int;
    auto    deinit() -> void;
    Options opts;

    SDL_Window*               window = nullptr;
    SDL_Renderer*             sdl    = nullptr;
    std::unique_ptr<Renderer> renderer;
    TextCache                 text;
    Sound                     sound;

    SimClock                     clock;
    DummyGnss                    gnss;
    RouterService                router;
    std::unique_ptr<Router>      detour_router; // D key: synchronous, main thread only (own actor)
    RouteTracker                 tracker;
    Ui                           ui;
    std::unique_ptr<MapRenderer> map;
    TileMap*                     tile_map = nullptr; // == map.get() when the real tiles are open

    // routing state
    SearchOptions options;
    Route         current_route;
    LatLon        dest;
    bool          have_dest    = false;
    bool          routing      = false;
    uint64_t      route_req_ns = 0; // wall time of the last request (headless waits for it, max 30 s)
    uint64_t      req_id       = 0;
    std::string   route_error;         // last failed search (shown briefly)
    double        route_error_at = -1; // real-time seconds when it failed
    double        real_time      = 0;  // accumulated real frame time
    double        rerouted_until = -1; // real time until which the "new route" notice shows
    int           shot_frames    = 0;  // --shot: frames rendered since the search finished

    // live state
    Fix                 last_fix;
    bool                north_up     = false;
    bool                running      = true;
    bool                pending_shot = false;
    double              arrived_at   = -1; // sim time of arrival (headless stops ~2s later)
    double              eta_base_sod = 0;  // seconds-of-day the sim clock's t=0 corresponds to
    SmoothZoom          zoom;
    SmoothHeading       view_heading;              // heading-up map rotation (eased)
    double              panel_shift = 0;           // 0..1, eased: main map anchor moves to the right half while the panel is open
    SmoothZoom          panel_zoom{0.6};           // enlarge panel scale (eases in as the point nears)
    size_t              panel_zoom_for = SIZE_MAX; // maneuver the panel zoom belongs to
    std::vector<double> route_cum;                 // cumulative length of current_route.shape (m)
    double              along_m = 0;               // our progress along the route (for the passed part)
    // 交差点名 for the next maneuver, looked up in the map when the route has none
    uint64_t    junction_route    = 0;
    size_t      junction_maneuver = SIZE_MAX;
    std::string junction_name;
    GeomBatch   geom; // route / car marker batch
    // guidance bookkeeping / logs (task 06)
    bool                    was_approaching   = false;
    size_t                  approach_maneuver = 0;
    double                  drive_log_every   = 0; // NAV_DRIVE_LOG=<sec>: periodic speed log (0 = off)
    double                  next_drive_log    = 0;
    std::vector<SDL_FPoint> route_px; // scratch: projected route

    // recording / script
    long                                        frame_no      = 0;
    long                                        record_no     = 0;
    long                                        last_recorded = -1;
    std::vector<std::pair<double, std::string>> script;
    size_t                                      script_idx = 0;

    // stats (wall-clock, nanoseconds)
    uint64_t stat_wall0      = 0;
    uint64_t stat_max_ns     = 0;
    long     stat_frames     = 0;
    uint64_t stat_map_ns     = 0; // map->draw time (main + panel) summed over the window
    uint64_t stat_map_max_ns = 0;
    uint64_t stat_busy_ns    = 0; // frame processing time (without vsync / --fps cap waits) summed over the window
    // last frame's breakdown, logged for frames over 33 ms (--stats)
    uint64_t prof_map_ns     = 0;
    int      prof_main_level = -1, prof_panel_level = -1;
    uint64_t prof_main_verts = 0, prof_panel_verts = 0;

    auto step(double real_dt) -> void;
    auto record_frame() -> void;
    auto draw_route(const MapView& view, int w, int h, bool emphasis) -> void;
    auto draw_maneuver_point(const MapView& view, size_t maneuver) -> void;
    auto panel_view(size_t maneuver, SDL_FRect rect) const -> std::optional<MapView>;
    auto panel_box_side(const UiState& s, size_t maneuver) const -> int;
    auto project_route(const MapView& view) -> void;
    auto set_label_keepout(const MapView& view, std::vector<SDL_FRect> mask, float route_hw) -> void;
    auto junction_for(size_t maneuver) -> const std::string&;
    auto draw_car(SDL_FPoint at, double rot_deg) -> void;
    auto update_stats(uint64_t frame_ns) -> void;
    auto create_window() -> bool;
    auto open_map() -> void;
    auto load_script(const std::string& path) -> void;
    auto dispatch_script(double sim_time) -> void;
    auto handle_key(const std::string& key) -> void;
    auto deviate() -> void;
    auto log_guidance(const GuidanceEvent& e) -> void;
    auto request_route(LatLon from, std::optional<double> heading = std::nullopt) -> void;
    auto apply_cond(const std::string& list) -> bool;
    auto overview_view() const -> MapView;
    auto draw_overview_overlay() -> void;
    auto poll_router() -> void;
    auto build_ui_state(const TrackState& track) -> UiState;
    auto render(const UiState& ui_state, const TrackState& track) -> void;
    auto save_png(const std::string& path) -> void;
    auto draw_icon_sheet(const std::string& path) -> void;
    auto screenshot(const std::string& dir) -> void;
};
