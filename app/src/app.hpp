#pragma once
#include <cmath>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <SDL3/SDL.h>

#include "args.hpp"
#include "clock.hpp"
#include "dummy_gnss.hpp"
#include "map_renderer.hpp"
#include "render/renderer.hpp"
#include "render/text.hpp"
#include "route_tracker.hpp"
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
class SmoothZoom {
  private:
    double mpp = -1;

  public:
    auto update(const double target, const double dt) -> void {
        if(mpp <= 0) {
            mpp = target;
            return;
        }
        const auto k = 1.0 - std::exp(-std::max(0.0, dt) / 1.5);
        mpp          = std::exp(std::log(mpp) + (std::log(target) - std::log(mpp)) * k);
    }

    auto current() const -> double {
        return mpp > 0 ? mpp : 6.0;
    }
};

class App {
  public:
    static constexpr auto canvas_w = 480;
    static constexpr auto canvas_h = 272;

    // one-time setup. Returns false (and logs) on fatal error.
    auto init(const Options& opts) -> bool;
    // run the main loop; returns process exit code.
    auto run() -> int;
    auto deinit() -> void;

  private:
    Options opts;

    SDL_Window*                   window   = nullptr;
    SDL_Renderer*                 sdl      = nullptr;
    std::unique_ptr<Renderer>     renderer;
    TextCache                     text;
    Sound                         sound;

    SimClock                      clock;
    DummyGnss                     gnss;
    RouterService                 router;
    std::unique_ptr<Router>       detour_router; // D key: synchronous, main thread only (own actor)
    RouteTracker                  tracker;
    Ui                            ui;
    std::unique_ptr<MapRenderer>  map;

    // routing state
    SearchOptions options;
    Route         current_route;
    LatLon        dest;
    bool          have_dest = false;
    bool          routing   = false;
    uint64_t      route_req_ns = 0;   // wall time of the last request (headless waits for it, max 30 s)
    uint64_t      req_id    = 0;
    std::string   route_error;          // last failed search (shown briefly)
    double        route_error_at = -1;  // real-time seconds when it failed
    double        real_time      = 0;   // accumulated real frame time
    int           shot_frames    = 0;   // --shot: frames rendered since the search finished

    // live state
    Fix    last_fix;
    bool   north_up    = false;
    bool   running     = true;
    bool   pending_shot = false;
    double arrived_at  = -1; // sim time of arrival (headless stops ~2s later)
    double eta_base_sod = 0; // seconds-of-day the sim clock's t=0 corresponds to
    SmoothZoom zoom;
    // guidance bookkeeping / logs (task 06)
    bool   was_approaching = false;
    size_t approach_maneuver = 0;
    double drive_log_every = 0;  // NAV_DRIVE_LOG=<sec>: periodic speed log (0 = off)
    double next_drive_log  = 0;
    std::vector<SDL_FPoint> route_px; // scratch: projected route

    // recording / script
    long                                 frame_no = 0;
    long                                 record_no     = 0;
    long                                 last_recorded = -1;
    std::vector<std::pair<double, std::string>> script;
    size_t                               script_idx = 0;

    // stats (wall-clock, nanoseconds)
    uint64_t stat_wall0   = 0;
    uint64_t stat_max_ns  = 0;
    long     stat_frames  = 0;
    uint64_t stat_map_ns     = 0; // map->draw time (main + panel) summed over the window
    uint64_t stat_map_max_ns = 0;

    auto step(double real_dt) -> void;
    auto record_frame() -> void;
    auto draw_route(const MapView& view, int w, int h, bool emphasis) -> void;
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
    auto build_ui_state(const TrackState& track) const -> UiState;
    auto render(const UiState& ui_state, const TrackState& track) -> void;
    auto save_png(const std::string& path) -> void;
    auto screenshot(const std::string& dir) -> void;
};
