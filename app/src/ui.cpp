#include "ui.hpp"

#include <array>
#include <cmath>
#include <cstdio>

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

auto Ui::draw(const Renderer& r, TextCache& text, const UiState& s, const int w, const int h) -> void {
    if(s.approaching && s.has_route && !s.arrived) {
        draw_enlarge_panel(r, text, s, w, h);
    }
    draw_info_band(r, text, s, w, h);
    draw_status_chips(r, text, s, w, h);

    if(s.arrived) {
        const auto bw = 160.f;
        const auto bh = 48.f;
        const auto bx = (w - bw) / 2;
        const auto by = (h - bh) / 2 - 10;
        r.fill_rect(bx, by, bw, bh, colors::band_bg);
        r.line(bx, by, bx + bw, by, 2, colors::green);
        r.line(bx, by + bh, bx + bw, by + bh, 2, colors::green);
        text.draw(FontSize::lg, "到着しました", w / 2.f, by + 10, Align::center, colors::green);
    }
    if(s.routing) {
        text.draw(FontSize::sm, "探索中...", 6, 4, Align::left, colors::cyan);
    }
}

auto Ui::draw_info_band(const Renderer& r, TextCache& text, const UiState& s, const int w, const int h) -> void {
    const auto bh = 34.f;
    const auto by = h - bh;
    r.fill_rect(0, by, float(w), bh, colors::band_bg);
    r.line(0, by, float(w), by, 2, colors::dim);

    if(!s.has_route) {
        text.draw(FontSize::sm, "ルートなし  (--from/--to または --preset)", 8, by + 9, Align::left, colors::sub);
        // still show speed on the right
    } else {
        // left: next maneuver arrow + distance
        draw_turn_arrow(r, 20, by + bh / 2, 26, s.next_dir, colors::arrow);
        text.draw(FontSize::md, fmt_distance(s.dist_to_next_m), 40, by + 6, Align::left, colors::txt);

        // center: remaining distance + ETA
        text.draw(FontSize::xs, "残り", w / 2.f - 70, by + 3, Align::left, colors::sub);
        text.draw(FontSize::sm, fmt_distance(s.remaining_m), w / 2.f - 70, by + 15, Align::left, colors::txt);
        text.draw(FontSize::xs, "到着", w / 2.f + 6, by + 3, Align::left, colors::sub);
        text.draw(FontSize::sm, fmt_clock(s.eta_clock_sec), w / 2.f + 6, by + 15, Align::left, colors::txt);
    }

    // right: speed
    auto spd = std::array<char, 16>();
    std::snprintf(spd.data(), spd.size(), "%d", int(std::round(s.speed_mps * 3.6)));
    text.draw(FontSize::lg, spd.data(), w - 42.f, by + 2, Align::right, colors::txt);
    text.draw(FontSize::xs, "km/h", w - 4.f, by + 16, Align::right, colors::sub);
}

auto Ui::draw_enlarge_panel(const Renderer& r, TextCache& text, const UiState& s, const int w, const int h) -> void {
    const auto pw = w / 2.f;
    const auto ph = float(h) - 34;
    r.fill_rect(0, 0, pw, ph, colors::panel_bg);
    r.line(pw, 0, pw, ph, 2, colors::route); // divider

    // big arrow
    draw_turn_arrow(r, pw / 2, 70, 90, s.next_dir, colors::arrow);

    // countdown distance
    text.draw(FontSize::lg, fmt_distance(s.dist_to_next_m), pw / 2, 120, Align::center, colors::txt);

    // road / direction name
    if(!s.next_road.empty()) {
        text.draw(FontSize::md, s.next_road, pw / 2, 158, Align::center, colors::txt);
    }
    if(!s.next_toward.empty()) {
        text.draw(FontSize::sm, s.next_toward + " 方面", pw / 2, 188, Align::center, colors::sub);
    }
    if(s.next_is_highway) {
        text.draw(FontSize::xs, "高速", 8, 8, Align::left, colors::orange);
    }
}

auto Ui::draw_status_chips(const Renderer& r, TextCache& text, const UiState& s, const int w, const int h) -> void {
    (void)r;
    (void)h;
    // top-right: search conditions + fast-forward + pause
    auto       x    = float(w) - 6;
    const auto y    = 4.f;
    const auto chip = [&](const std::string& label, const bool on) {
        const auto col = on ? colors::cyan : colors::dim;
        text.draw(FontSize::xs, label, x, y, Align::right, col);
        auto wpx = 0;
        auto hpx = 0;
        text.measure(FontSize::xs, label, &wpx, &hpx);
        x -= wpx + 8;
    };
    if(s.paused) {
        chip("P", true);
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
}
