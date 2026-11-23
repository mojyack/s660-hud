#pragma once
#include <functional>
#include <string>

#include "nav_types.hpp"
#include "render/renderer.hpp"
#include "render/text.hpp"

// On-screen chrome drawn on top of the map (§2-6): the always-on info band
// (next-maneuver arrow + distance, remaining distance, ETA, speed) and, when a
// maneuver is near, the left-half enlarge panel (big arrow, countdown, road /
// direction name). The skeleton fills it from dummy/stub values; later tasks feed
// real guidance. Text is >= 12px and strokes >= 2px per §2-8.
struct UiState {
    bool has_route   = false;
    bool approaching = false;
    bool arrived     = false;
    bool routing     = false; // a search is running
    bool north_up    = false;
    bool paused      = false;
    double speed_mult = 1;

    TurnDir     next_dir = TurnDir::none;
    bool        next_is_highway = false;
    double      dist_to_next_m = 0;
    double      remaining_m    = 0;
    double      eta_clock_sec  = -1; // seconds since midnight, or <0 if unknown
    double      speed_mps      = 0;
    std::string next_road;  // road being entered
    std::string next_toward; // 方面

    // search condition indicators (§2-4)
    bool use_tolls = true;
    bool winding   = false;
    bool wide      = false;
};

class Ui {
  public:
    static constexpr auto band_h = 38.f; // info band height (bottom of the canvas)

    // is the left-half enlarge panel shown for this state?
    static auto panel_open(const UiState& s) -> bool {
        return s.approaching && s.has_route && !s.arrived;
    }
    // left-half panel rect, and the enlarged-map viewport inside it
    static auto panel_rect(int w, int h) -> SDL_FRect;
    static auto panel_map_rect(int w, int h) -> SDL_FRect;

    // Draw the overlay into the (0,0,w,h) logical rect, on top of the main map.
    // When the panel is open, `draw_panel_map(rect)` is called after the panel
    // background and before its frame/arrow/text, with a clip rect already set to
    // `rect`; the app draws the enlarged map + route there (may be empty).
    auto draw(const Renderer& r, TextCache& text, const UiState& s, int w, int h,
              const std::function<void(SDL_FRect)>& draw_panel_map = {}) -> void;

  private:
    auto draw_info_band(const Renderer& r, TextCache& text, const UiState& s, int w, int h) -> void;
    auto draw_enlarge_panel(const Renderer& r, TextCache& text, const UiState& s, int w, int h,
                            const std::function<void(SDL_FRect)>& draw_panel_map) -> void;
    auto draw_status_chips(const Renderer& r, TextCache& text, const UiState& s, int w, int h) -> void;
};

// arrow pointing per a turn direction, centred at (cx,cy), roughly `size` tall.
auto draw_turn_arrow(const Renderer& r, float cx, float cy, float size, TurnDir dir, Color col) -> void;

auto fmt_distance(double meters) -> std::string; // "300m" / "1.2km"
auto fmt_clock(double seconds_of_day) -> std::string; // "14:05"
