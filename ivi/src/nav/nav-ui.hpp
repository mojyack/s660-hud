#pragma once
#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "../core/anim.hpp"
#include "../core/colors.hpp"
#include "../core/render/renderer.hpp"
#include "../core/render/text.hpp"
#include "enforcement.hpp"
#include "nav-types.hpp"

// On-screen chrome drawn on top of the map (§2-6): the always-on info band
// (next-maneuver arrow + distance, remaining distance, ETA, speed), the small
// status strip (top right), notices (searching / failed / arrived) and, when a
// maneuver is near, the left-half enlarge panel (enlarged map, big arrow,
// countdown, junction / road / direction names). Text >= 12px, strokes >= 2px
// (§2-8).
struct UiState {
    bool   has_route   = false;
    bool   approaching = false;
    bool   arrived     = false;
    bool   routing     = false; // a search is running
    bool   positioning = false; // a search waits for the GNSS fix
    bool   rerouting   = false; // ... because we left the route
    bool   off_route   = false; // away from the route (no search yet)
    bool   joining     = false; // off the roads, the route starts away (route-tracker.hpp)
    bool   rerouted    = false; // a reroute has just delivered a new route
    bool   north_up    = false;
    bool   paused      = false;
    double speed_mult  = 1;

    // next guided maneuver
    uint64_t     route_id         = 0;        // with next_index: which point the panel shows
    size_t       next_index       = SIZE_MAX; // index in the route's maneuvers
    ManeuverType next_type        = ManeuverType::turn;
    TurnDir      next_dir         = TurnDir::none;
    int          next_turn_degree = 0;
    bool         next_is_highway  = false;
    double       dist_to_next_m   = 0;
    std::string  next_road;          // road being entered
    std::string  next_ref;           // its route number ("56", "E11")
    std::string  next_toward;        // 方面
    std::string  next_junction;      // 交差点名 / JCT name
    int          panel_box_side = 0; // top corner of the panel map for the big arrow: -1 left, +1 right, 0 = by the turn direction

    double remaining_m   = 0;
    double eta_clock_sec = -1; // seconds since midnight, or <0 if unknown (measuring the pace: "計測中")
    double speed_mps     = 0;

    std::string error;     // failed search notice ("" = none)
    std::string dest_name; // "" = unknown

    // enforcement warning tile (docs/enforcement.md)
    struct Enf {
        bool     active    = false;
        uint32_t idx       = 0; // which point (a different one crossfades the content)
        EnfKind  kind      = EnfKind::orbis;
        uint16_t limit_kmh = 0;
        double   dist_m    = 0;
        float    frac      = 1;     // remaining / start distance (the gauge)
        bool     over      = false; // over the limit: the speed turns red
        uint32_t beeps     = 0;     // sounds so far (a change flashes the tile's top line)
    } enf;

    // search condition indicators (§2-4)
    bool use_tolls = true;
    bool winding   = false;
    bool wide      = false;
};

struct Ui {
    static constexpr auto band_h      = 30.f; // info band height (bottom of the canvas)
    static constexpr auto status_h    = 19.f; // status strip height (top right)
    static constexpr auto panel_map_h = 136.f;
    static constexpr auto notice_y    = 38.f; // notice pill top, under the status pill // enlarged map height inside the panel

    // is the left-half enlarge panel shown for this state?
    static auto panel_open(const UiState& s) -> bool {
        return s.approaching && s.has_route && !s.arrived;
    }
    // left-half panel rect, and the enlarged-map viewport inside it
    static auto panel_rect(int w, int h) -> FRect;
    static auto panel_map_rect(int w, int h) -> FRect;
    // big arrow box (inside the panel map; the map keeps labels out of it).
    // In the top corner away from the turn, so it does not hide the road taken.
    static auto panel_arrow_rect(const UiState& s, int w, int h) -> FRect;
    // the small "高速" tag in the other top corner of the panel map
    static auto panel_tag_rect(const UiState& s, int w, int h) -> FRect;

    // screen rects covered by the chrome as of the last update (status strip as
    // of the last draw, info band, panel, notices): the map places no labels there
    auto chrome_rects(int w, int h) const -> std::vector<FRect>;

    // motion: call once per frame with the new state before draw()
    auto update(const UiState& s, double real_dt) -> void;
    struct Notice {
        const char* msg = nullptr; // nullptr = none
        Color       col = colors::cyan;
    };
    struct Chip {
        Crossfade<std::string> label;
        Anim                   shown;
        Anim                   on;
    };
    bool                    started = false;
    Anim                    panel   = {0, 0.3f}; // enlarge panel slide-in; the main map and the notice move with it
    Crossfade<UiState>      panel_s;             // panel content (crossfades to the next point; frozen while closing)
    Crossfade<UiState>      band_s;              // info band content (arrow / mode)
    Crossfade<bool>         eta_s;               // the ETA value: "計測中" (true) <-> the clock
    double                  eta_last = -1;       // last known ETA (the clock keeps it while fading out)
    Anim                    notice   = {0, 0.25f};
    Crossfade<Notice>       notice_s;
    std::array<Chip, 6>     chips;                  // status strip: heading, toll, winding, wide, fast-forward, pause
    Anim                    enf = {0, 0.3f};        // enforcement tile: slides in from the right, fades
    Crossfade<UiState::Enf> enf_s;                  // its content (another point crossfades)
    Anim                    enf_over  = {0, 0.25f}; // speed number white -> red
    float                   enf_flash = 0;          // edge flash on each sound, 1 -> 0 in 0.4 s
    uint32_t                enf_beeps = 0;

    static constexpr auto enf_tile_w = 76.f, enf_tile_h = 100.f;
    static auto           enf_tile_rect(int w, int h) -> FRect;

    // Draw the overlay into the (0,0,w,h) logical rect, on top of the main map.
    // When the panel is open, `draw_panel_map(rect)` is called after the panel
    // background and before its frame/arrow/text, with a clip rect already set to
    // `rect`; the app draws the enlarged map + route there (may be empty).

    auto      draw(const Renderer& r, TextCache& text, const UiState& s, int w, int h,
                   const std::function<void(FRect)>& draw_panel_map = {}) -> void;
    GeomBatch batch;
    float     status_w = 160; // width of the status strip at the last draw

    auto draw_info_band(const Renderer& r, TextCache& text, const UiState& s, int w, int h) -> void;
    auto draw_band_content(const Renderer& r, TextCache& text, const UiState& s, float bot, float alpha) -> void;
    auto draw_enlarge_panel(const Renderer& r, TextCache& text, int w, int h, const std::function<void(FRect)>& draw_panel_map) -> void;
    auto draw_panel_content(const Renderer& r, TextCache& text, const UiState& s, int w, int h, float dx) -> void;
    auto draw_status(const Renderer& r, TextCache& text, int w) -> void;
    auto draw_notices(const Renderer& r, TextCache& text, int w) -> void;
    auto draw_enf_tile(const Renderer& r, TextCache& text, int w, int h) -> void;
    auto draw_enf_content(const Renderer& r, TextCache& text, const UiState::Enf& e, FRect box) -> void;
};

// enforcement-point icons (map and tile), about 18 px, centred on (cx,cy):
// the shapes go into `b` (flush it), then enf_icon_letter() draws the letter
// of the kinds that have one on top
auto enf_icon_shape(GeomBatch& b, EnfKind kind, float cx, float cy) -> void;
auto enf_icon_letter(TextCache& text, EnfKind kind, float cx, float cy, bool subpx = false) -> void;
auto enf_color(EnfKind kind) -> Color;
auto enf_name(EnfKind kind) -> const char*;

// the same shapes antialiased, for the map (moving at fractional px): an RGBA
// sheet of enf_kinds cells of enf_cell px, kind k centred in cell k - 1 on
// whole px (as enf_icon_shape at a whole-px centre), transparent around
constexpr auto enf_cell  = 26;
constexpr auto enf_kinds = 6;

auto enf_icon_sheet() -> std::vector<uint8_t>; // (enf_cell * enf_kinds) x enf_cell

// maneuver arrow (shape per type / turn degree), centred at (cx,cy) in a box
// about `size` px square, with a dark outline. Queued into `b`; the caller flushes.
auto draw_maneuver_icon(GeomBatch& b, float cx, float cy, float size, ManeuverType type, TurnDir dir, int turn_degree,
                        bool highlight = true) -> void;

// route-number shield ("56", "E11") with its left edge at x, vertically centred
// on cy; returns its width
auto draw_shield(const Renderer& r, TextCache& text, FontSize f, const std::string& ref, float x, float cy, bool expressway) -> float;

// what to do at a maneuver, in short ("左折", "分岐 右方向"): when nothing is named
auto maneuver_phrase(ManeuverType type, TurnDir dir) -> std::string;

auto fmt_distance(double meters) -> std::string;      // "300m" / "1.2km" / "123km"
auto fmt_clock(double seconds_of_day) -> std::string; // "14:05"
