#include "ui.hpp"

#include <array>
#include <cmath>
#include <cstdio>
#include <vector>

#include "colors.hpp"

auto fmt_distance(const double meters) -> std::string {
    auto buf = std::array<char, 32>();
    if(meters < 1000) {
        const auto rounded = int(std::round(meters / 10.0)) * 10;
        std::snprintf(buf.data(), buf.size(), "%dm", rounded);
    } else {
        std::snprintf(buf.data(), buf.size(), "%.1fkm", meters / 1000.0);
    }
    return buf.data();
}

auto fmt_clock(const double seconds_of_day) -> std::string {
    if(seconds_of_day < 0) {
        return "--:--";
    }
    const auto total = int(seconds_of_day) % 86400;
    auto       buf   = std::array<char, 16>();
    std::snprintf(buf.data(), buf.size(), "%02d:%02d", total / 3600, (total % 3600) / 60);
    return buf.data();
}

namespace {
auto turn_angle_deg(const TurnDir dir) -> double {
    switch(dir) {
    case TurnDir::slight_left:
        return -35;
    case TurnDir::left:
        return -80;
    case TurnDir::sharp_left:
        return -125;
    case TurnDir::slight_right:
        return 35;
    case TurnDir::right:
        return 80;
    case TurnDir::sharp_right:
        return 125;
    case TurnDir::uturn:
        return -165;
    case TurnDir::straight:
    case TurnDir::none:
    default:
        return 0;
    }
}
} // namespace

auto draw_turn_arrow(const Renderer& r, const float cx, const float cy, const float size, const TurnDir dir, const Color col) -> void {
    const auto a    = turn_angle_deg(dir) * geo::deg2rad;
    const auto dx   = std::sin(a);
    const auto dy   = -std::cos(a);
    const auto base = SDL_FPoint{cx, cy + size * 0.45f};
    const auto mid  = SDL_FPoint{cx, cy - size * 0.05f};
    const auto tip  = SDL_FPoint{float(mid.x + dx * size * 0.5f), float(mid.y + dy * size * 0.5f)};
    const auto w    = size * 0.16f;

    // shaft: up from base to the bend, then out toward the tip
    r.line(base.x, base.y, mid.x, mid.y, w, col);
    r.line(mid.x, mid.y, tip.x, tip.y, w, col);

    // arrowhead
    const auto hl  = size * 0.3f;
    const auto hw  = size * 0.22f;
    const auto bx  = tip.x - float(dx * hl);
    const auto by  = tip.y - float(dy * hl);
    const auto nx  = float(-dy);
    const auto ny  = float(dx);
    r.triangle(tip, {bx + nx * hw, by + ny * hw}, {bx - nx * hw, by - ny * hw}, col);
}

auto Ui::panel_rect(const int w, const int h) -> SDL_FRect {
    return SDL_FRect{0, 0, w / 2.f, float(h) - band_h};
}

auto Ui::panel_map_rect(const int w, const int h) -> SDL_FRect {
    const auto p = panel_rect(w, h);
    return SDL_FRect{4, 4, p.w - 8, 132};
}

auto Ui::draw(const Renderer& r, TextCache& text, const UiState& s, const int w, const int h,
              const std::function<void(SDL_FRect)>& draw_panel_map) -> void {
    if(panel_open(s)) {
        draw_enlarge_panel(r, text, s, w, h, draw_panel_map);
    }
    draw_info_band(r, text, s, w, h);
    draw_status_chips(r, text, s, w, h);

    if(s.arrived) {
        const auto bw = 180.f;
        const auto bh = 52.f;
        const auto bx = (w - bw) / 2;
        const auto by = (h - band_h - bh) / 2;
        r.fill_rect(bx, by, bw, bh, colors::band_bg);
        r.line(bx, by + 1, bx + bw, by + 1, 2, colors::green);
        r.line(bx, by + bh - 1, bx + bw, by + bh - 1, 2, colors::green);
        text.draw(FontSize::lg, "到着しました", w / 2.f, by + 5, Align::center, colors::green);
    }
    if(s.routing) {
        const auto x = panel_open(s) ? w / 2.f + 6 : 6.f;
        text.draw(FontSize::sm, "探索中...", x, 4, Align::left, colors::cyan);
    }
}

auto Ui::draw_info_band(const Renderer& r, TextCache& text, const UiState& s, const int w, const int h) -> void {
    const auto by = h - band_h;
    r.fill_rect(0, by, float(w), band_h, colors::band_bg);
    r.line(0, by + 1, float(w), by + 1, 2, colors::dim);

    // label (xs) followed by a value (md), sharing a visual baseline
    const auto pair = [&](const float x, const std::string& label, const std::string& value) {
        auto lw = 0;
        auto lh = 0;
        text.measure(FontSize::xs, label, &lw, &lh);
        text.draw(FontSize::xs, label, x, by + 13, Align::left, colors::sub);
        text.draw(FontSize::md, value, x + lw + 4, by + 5, Align::left, colors::txt);
    };

    if(!s.has_route) {
        text.draw(FontSize::sm, "ルートなし", 10, by + 9, Align::left, colors::sub);
    } else {
        // left: next maneuver arrow + distance
        draw_turn_arrow(r, 20, by + band_h / 2 + 1, 28, s.next_dir, colors::arrow);
        text.draw(FontSize::md, fmt_distance(s.dist_to_next_m), 40, by + 5, Align::left, colors::txt);
        // centre: remaining distance + ETA
        pair(136, "残り", fmt_distance(s.remaining_m));
        pair(254, "到着", fmt_clock(s.eta_clock_sec));
    }

    // right: speed
    auto spd = std::array<char, 16>();
    std::snprintf(spd.data(), spd.size(), "%d", int(std::round(s.speed_mps * 3.6)));
    text.draw(FontSize::lg, spd.data(), w - 42.f, by - 1, Align::right, colors::txt);
    text.draw(FontSize::xs, "km/h", w - 4.f, by + 15, Align::right, colors::sub);
}

auto Ui::draw_enlarge_panel(const Renderer& r, TextCache& text, const UiState& s, const int w, const int h,
                            const std::function<void(SDL_FRect)>& draw_panel_map) -> void {
    const auto p = panel_rect(w, h);
    const auto m = panel_map_rect(w, h);
    r.fill_rect(p.x, p.y, p.w, p.h, colors::panel_bg);

    // enlarged map around the maneuver point (drawn by the app)
    if(draw_panel_map) {
        const auto clip = SDL_Rect{int(m.x), int(m.y), int(m.w), int(m.h)};
        r.clip(&clip);
        draw_panel_map(m);
        r.clip(nullptr);
    } else {
        r.fill_rect(m.x, m.y, m.w, m.h, colors::panel_fg);
    }
    // frame of the map viewport
    r.line(m.x, m.y, m.x + m.w, m.y, 2, colors::dim);
    r.line(m.x, m.y + m.h, m.x + m.w, m.y + m.h, 2, colors::dim);
    r.line(m.x, m.y, m.x, m.y + m.h, 2, colors::dim);
    r.line(m.x + m.w, m.y, m.x + m.w, m.y + m.h, 2, colors::dim);

    // big turn arrow in a backing box at the map's top-left
    const auto ab = 58.f;
    r.fill_rect(m.x + 4, m.y + 4, ab, ab, colors::band_bg);
    draw_turn_arrow(r, m.x + 4 + ab / 2, m.y + 4 + ab / 2 + 2, 50, s.next_dir, colors::arrow);
    if(s.next_is_highway) {
        text.draw(FontSize::xs, "高速", m.x + m.w - 6, m.y + 4, Align::right, colors::orange);
    }

    // countdown distance, road / direction name
    const auto tx = p.x + 10;
    text.draw(FontSize::lg, fmt_distance(s.dist_to_next_m), tx, m.y + m.h + 2, Align::left, colors::txt);
    if(!s.next_road.empty()) {
        text.draw(FontSize::md, s.next_road, tx, m.y + m.h + 40, Align::left, colors::txt);
    }
    if(!s.next_toward.empty()) {
        text.draw(FontSize::sm, s.next_toward + " 方面", tx, m.y + m.h + 68, Align::left, colors::sub);
    }

    // divider between the panel and the live map on the right
    r.line(p.w - 1, 0, p.w - 1, p.h, 2, colors::route);
}

auto Ui::draw_status_chips(const Renderer& r, TextCache& text, const UiState& s, const int w, const int h) -> void {
    (void)h;
    // top-right: heading mode, search conditions, fast-forward, pause
    // laid out right-to-left; collected first so a backing strip can go under them
    struct Chip {
        std::string label;
        bool        on;
    };
    auto chips = std::vector<Chip>();
    const auto chip = [&](const std::string& label, const bool on) {
        chips.push_back({label, on});
    };
    if(s.paused) {
        chip("停止中", true);
    }
    if(s.speed_mult > 1.5) {
        auto b = std::array<char, 8>();
        std::snprintf(b.data(), b.size(), "x%d", int(s.speed_mult));
        chip(b.data(), true);
    }
    chip("広", s.wide);
    chip("曲", s.winding);
    chip("有料", s.use_tolls);
    chip(s.north_up ? "N↑" : "進↑", true);

    auto widths = std::vector<int>();
    auto total  = 0.f;
    for(const auto& c : chips) {
        auto wpx = 0;
        auto hpx = 0;
        text.measure(FontSize::xs, c.label, &wpx, &hpx);
        widths.push_back(wpx);
        total += wpx + 8;
    }
    r.fill_rect(float(w) - total - 6, 0, total + 6, 24, colors::band_bg);
    auto x = float(w) - 6;
    for(auto i = size_t(0); i < chips.size(); i += 1) {
        text.draw(FontSize::xs, chips[i].label, x, 2, Align::right, chips[i].on ? colors::cyan : colors::off);
        x -= widths[i] + 8;
    }
}
