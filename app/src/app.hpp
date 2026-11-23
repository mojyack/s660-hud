#pragma once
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
    RouteTracker                  tracker;
    Ui                            ui;
    std::unique_ptr<MapRenderer>  map;

    // routing state
    SearchOptions options;
    Route         current_route;
    LatLon        dest;
    bool          have_dest = false;
    bool          routing   = false;
    uint64_t      req_id    = 0;

    // live state
    Fix    last_fix;
    bool   north_up    = false;
    bool   running     = true;
    bool   pending_shot = false;
    double arrived_at  = -1; // sim time of arrival (headless stops ~2s later)

    // recording / script
    long                                 frame_no = 0;
    long                                 shot_no  = 0;
    std::vector<std::pair<double, std::string>> script;
    size_t                               script_idx = 0;

    // stats (wall-clock, nanoseconds)
    uint64_t stat_wall0   = 0;
    uint64_t stat_max_ns  = 0;
    long     stat_frames  = 0;

    auto step() -> void;
    auto update_stats(uint64_t frame_ns) -> void;
    auto create_window() -> bool;
    auto load_script(const std::string& path) -> void;
    auto dispatch_script(double sim_time) -> void;
    auto handle_key(const std::string& key) -> void;
    auto request_route(LatLon from) -> void;
    auto poll_router() -> void;
    auto build_ui_state(const TrackState& track) const -> UiState;
    auto render(const UiState& ui_state, const MapView& view) -> void;
    auto save_png(const std::string& path) -> void;
    auto screenshot(const std::string& dir) -> void;
};
