#include "nav-ui.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <vector>

#include "../core/colors.hpp"

auto fmt_distance(const double meters) -> std::string {
    auto buf = std::array<char, 32>();
    if(meters < 995) {
        // 10 m steps (the countdown); never "0m" while still approaching
        const auto rounded = std::max(0, int(std::round(meters / 10.0)) * 10);
        std::snprintf(buf.data(), buf.size(), "%dm", rounded);
    } else if(meters < 99950) {
        std::snprintf(buf.data(), buf.size(), "%.1fkm", meters / 1000.0);
    } else {
        std::snprintf(buf.data(), buf.size(), "%dkm", int(std::round(meters / 1000.0)));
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
// nominal pixel size of each FontSize (TextCache::init)
constexpr float font_px[] = {13, 15, 20, 28, 36};

// TextCache draws from the top of the line box (Noto CJK: 1.45 em tall, the
// glyphs' visual centre ~0.74 em below the top): top y that centres `f` on cy
auto text_top(const FontSize f, const float cy) -> float {
    return std::round(cy - font_px[size_t(f)] * 0.74f);
}

auto dir_angle_deg(const TurnDir dir) -> double {
    switch(dir) {
    case TurnDir::slight_left:
        return -40;
    case TurnDir::left:
        return -90;
    case TurnDir::sharp_left:
        return -135;
    case TurnDir::slight_right:
        return 40;
    case TurnDir::right:
        return 90;
    case TurnDir::sharp_right:
        return 135;
    case TurnDir::uturn:
        return 180;
    default:
        return 0;
    }
}

auto is_left(const TurnDir d) -> bool {
    return d == TurnDir::slight_left || d == TurnDir::left || d == TurnDir::sharp_left;
}

auto is_right(const TurnDir d) -> bool {
    return d == TurnDir::slight_right || d == TurnDir::right || d == TurnDir::sharp_right;
}

// exit angle of a turn (deg, 0 = straight on, + = right): Valhalla's
// turn_degree when it agrees with the direction class, else the class's nominal angle
auto turn_angle(const TurnDir dir, const int turn_degree) -> double {
    auto td = double(((turn_degree % 360) + 360) % 360);
    if(td > 180) {
        td -= 360;
    }
    const auto nominal = dir_angle_deg(dir);
    if(dir == TurnDir::straight || dir == TurnDir::none) {
        return std::abs(td) < 30 ? td : 0.0;
    }
    if((is_left(dir) && td < -15) || (is_right(dir) && td > 15)) {
        return std::clamp(td, -150.0, 150.0);
    }
    return nominal;
}

constexpr auto icon_fill    = colors::arrow;
constexpr auto icon_dim     = Color{92, 106, 128};
constexpr auto icon_outline = Color{2, 8, 16};

struct Stroke {
    std::vector<FPoint> pts; // unit coords (box -50..50, y down)
    bool                head = true;
    bool                dim  = false;
};

// Draws the strokes of an icon: all outlines, then the dim branches, then the
// path taken, so the highlighted path always reads on top.
struct IconPainter {
    GeomBatch& b;
    float      cx, cy, u; // centre, px per unit
    float      shaft;     // shaft width (px)
    float      ol;        // outline width (px, each side)

    auto map(const FPoint p) const -> FPoint {
        return {cx + p.x * u, cy + p.y * u};
    }

    auto stroke(const Stroke& s, const bool outline, const Color col) const -> void {
        if(s.pts.size() < 2) {
            return;
        }
        auto pts = std::vector<FPoint>();
        for(const auto& p : s.pts) {
            pts.push_back(map(p));
        }
        const auto grow   = outline ? ol : 0.f;
        const auto head_l = 30 * u;
        const auto head_w = 22 * u; // half width
        if(s.head) {
            // end direction, and pull the shaft back so it hides under the head
            const auto e  = pts.back();
            const auto pv = pts[pts.size() - 2];
            const auto dx = e.x - pv.x;
            const auto dy = e.y - pv.y;
            const auto l  = std::sqrt(dx * dx + dy * dy);
            if(l > 1e-3f) {
                const auto ux   = dx / l;
                const auto uy   = dy / l;
                const auto back = std::min(l, head_l * 0.6f);
                pts.back()      = {e.x - ux * back, e.y - uy * back};
                b.polyline(pts.data(), pts.size(), shaft + grow * 2, col);
                // arrowhead triangle (grown by `grow` for the outline)
                const auto tip = FPoint{e.x + ux * grow * 1.6f, e.y + uy * grow * 1.6f};
                const auto bx  = e.x - ux * (head_l + grow);
                const auto by  = e.y - uy * (head_l + grow);
                const auto hw  = head_w + grow * 1.6f;
                b.tri(tip, {bx - uy * hw, by + ux * hw}, {bx + uy * hw, by - ux * hw}, col);
                return;
            }
        }
        b.polyline(pts.data(), pts.size(), shaft + grow * 2, col);
    }
};

auto arc_points(std::vector<FPoint>& out, const FPoint c, const float r, const float a0_deg, const float a1_deg) -> void {
    const auto n = std::max(2, int(std::fabs(a1_deg - a0_deg) / 12.f) + 1);
    for(auto i = 0; i <= n; i += 1) {
        const auto a = (a0_deg + (a1_deg - a0_deg) * float(i) / float(n)) * pi_f / 180.f;
        out.push_back({c.x + r * std::cos(a), c.y + r * std::sin(a)});
    }
}
} // namespace

auto draw_maneuver_icon(GeomBatch& b, const float cx, const float cy, const float size, const ManeuverType type, const TurnDir dir,
                        const int turn_degree, const bool highlight) -> void {
    const auto u  = size / 100.f;
    auto       ip = IconPainter{b, cx, cy, u, std::max(3.f, 14 * u), std::max(2.f, 4 * u)};

    // destination: checkered goal flag
    if(type == ManeuverType::destination) {
        const auto pole_a = ip.map({-20, 44});
        const auto pole_b = ip.map({-20, -44});
        b.line(pole_a, pole_b, std::max(3.f, 7 * u) + ip.ol * 2, icon_outline);
        const auto fx = cx - 20 * u;
        const auto fy = cy - 44 * u;
        const auto fw = 48 * u;
        const auto fh = 33 * u;
        b.rect(fx - ip.ol, fy - ip.ol, fw + ip.ol * 2, fh + ip.ol * 2, icon_outline);
        b.line(pole_a, pole_b, std::max(3.f, 7 * u), colors::txt);
        b.rect(fx, fy, fw, fh, colors::txt);
        for(auto j = 0; j < 3; j += 1) {
            for(auto i = 0; i < 4; i += 1) {
                if((i + j) % 2 == 0) {
                    b.rect(fx + fw * i / 4, fy + fh * j / 3, fw / 4, fh / 3, Color{30, 34, 44});
                }
            }
        }
        return;
    }

    auto strokes = std::vector<Stroke>();
    switch(type) {
    case ManeuverType::roundabout: {
        // left-hand traffic: clockwise on screen, entering at the bottom
        ip.shaft        = std::max(3.f, 11 * u);
        const auto c    = FPoint{0, -6};
        const auto R    = 24.f;
        auto       tdeg = float(((turn_degree % 360) + 360) % 360);
        if(tdeg > 180) {
            tdeg -= 360;
        }
        const auto th = tdeg * pi_f / 180.f;
        // exit heading th (0 = up, + = right) -> screen angle of the exit point
        auto alpha = std::atan2(-std::cos(th), std::sin(th)) * 180.f / pi_f;
        while(alpha <= 90 + 20) {
            alpha += 360;
        }
        auto s = Stroke{};
        s.pts.push_back({0, 46});
        arc_points(s.pts, c, R, 90, alpha);
        const auto ex = std::cos(alpha * pi_f / 180.f);
        const auto ey = std::sin(alpha * pi_f / 180.f);
        s.pts.push_back({c.x + ex * (R + 26), c.y + ey * (R + 26)});
        // the ring itself, dim
        auto ring = Stroke{{}, false, true};
        arc_points(ring.pts, c, R, 0, 360);
        strokes.push_back(ring);
        strokes.push_back(s);
        break;
    }
    case ManeuverType::fork:
    case ManeuverType::exit: {
        const auto left  = is_left(dir) || (type == ManeuverType::exit && (dir == TurnDir::none || dir == TurnDir::straight));
        const auto right = is_right(dir);
        const auto sx    = left ? -1.f : 1.f;
        const auto split = FPoint{0, 8};
        if(type == ManeuverType::exit) {
            // main road carries straight on (dim), the ramp branches off
            strokes.push_back(Stroke{{{0, 46}, split, {0, -46}}, false, true});
            strokes.push_back(Stroke{{{0, 46}, split, {sx * 30, -36}}, true, false});
        } else if(left || right) {
            strokes.push_back(Stroke{{{0, 46}, split, {-sx * 28, -38}}, false, true});
            strokes.push_back(Stroke{{{0, 46}, split, {sx * 28, -38}}, true, false});
        } else {
            strokes.push_back(Stroke{{split, {-28, -38}}, false, true});
            strokes.push_back(Stroke{{split, {28, -38}}, false, true});
            strokes.push_back(Stroke{{{0, 46}, split, {0, -44}}, true, false});
        }
        break;
    }
    case ManeuverType::merge: {
        // we join a road on the side the merge goes toward (default: right,
        // as on-ramps join from the left in Japan)
        const auto sx = is_left(dir) ? -1.f : 1.f;
        strokes.push_back(Stroke{{{sx * 12, 46}, {sx * 12, -46}}, false, true});
        strokes.push_back(Stroke{{{-sx * 24, 46}, {-sx * 24, 22}, {sx * 12, -12}, {sx * 12, -42}}, true, false});
        break;
    }
    case ManeuverType::turn:
    default: {
        if(dir == TurnDir::uturn) {
            // U-turn, to the right unless Valhalla says left (turn_degree 181..359)
            const auto td = ((turn_degree % 360) + 360) % 360;
            const auto sx = (td > 180 && td < 360) ? -1.f : 1.f;
            auto       s  = Stroke{};
            s.pts.push_back({-sx * 18, 46});
            auto arc = std::vector<FPoint>();
            arc_points(arc, {0, -10}, 18, 180, 360);
            for(const auto& p : arc) {
                s.pts.push_back({p.x * sx, p.y});
            }
            s.pts.push_back({sx * 18, 34});
            strokes.push_back(s);
            break;
        }
        const auto a = float(turn_angle(dir, turn_degree));
        if(std::fabs(a) < 5) {
            strokes.push_back(Stroke{{{0, 46}, {0, -44}}, true, false});
            break;
        }
        // stem up, a rounded bend (radius R) to the exit heading, then out
        // along it; shifted against the turn so the glyph sits centred
        const auto sx    = a < 0 ? -1.f : 1.f;
        const auto th    = std::fabs(a) * pi_f / 180.f;
        const auto sharp = std::fabs(a) > 115;
        const auto R     = 14.f;
        const auto len   = sharp ? 40.f : 32.f;
        const auto x0    = -sx * std::sin(th) * (sharp ? 18.f : 20.f);
        const auto y0    = sharp ? -14.f : std::fabs(a) > 60 ? 6.f
                                                             : 0.f;
        auto       st    = Stroke{};
        st.pts.push_back({x0, 46});
        for(auto i = 0; i <= 8; i += 1) {
            const auto h = th * float(i) / 8.f; // heading so far (0 = up)
            st.pts.push_back({x0 + sx * (R - R * std::cos(h)), y0 - R * std::sin(h)});
        }
        const auto e = st.pts.back();
        st.pts.push_back({e.x + sx * std::sin(th) * len, e.y - std::cos(th) * len});
        strokes.push_back(st);
        break;
    }
    }
    for(const auto& s : strokes) {
        ip.stroke(s, true, icon_outline);
    }
    for(const auto& s : strokes) {
        if(s.dim) {
            ip.stroke(s, false, icon_dim);
        }
    }
    for(const auto& s : strokes) {
        if(!s.dim) {
            ip.stroke(s, false, highlight ? icon_fill : colors::txt);
        }
    }
}

auto draw_shield(const Renderer& r, TextCache& text, const FontSize f, const std::string& ref, const float x, const float cy, const bool expressway) -> float {
    const auto tw = float(text.width(f, ref));
    const auto h  = font_px[size_t(f)] + 4;
    const auto w  = std::max(h, tw + 10);
    const auto bg = expressway ? Color{24, 110, 62} : Color{36, 78, 170};
    r.fill_rect(x, cy - h / 2, w, h, colors::txt);
    r.fill_rect(x + 2, cy - h / 2 + 2, w - 4, h - 4, bg);
    text.draw(f, ref, x + w / 2, text_top(f, cy), Align::center, colors::txt);
    return w;
}

auto Ui::panel_rect(const int w, const int h) -> FRect {
    return FRect{0, 0, w / 2.f, float(h) - band_h};
}

auto Ui::panel_map_rect(const int w, const int h) -> FRect {
    const auto p = panel_rect(w, h);
    return FRect{0, 0, p.w - 2, panel_map_h};
}

namespace {
// does the maneuver lead off to the left (as the icon draws it)?
auto turns_left(const UiState& s) -> bool {
    switch(s.next_type) {
    case ManeuverType::exit:
        return is_left(s.next_dir) || s.next_dir == TurnDir::none || s.next_dir == TurnDir::straight;
    case ManeuverType::roundabout: {
        const auto td = ((s.next_turn_degree % 360) + 360) % 360;
        return td > 180;
    }
    case ManeuverType::turn:
        if(s.next_dir == TurnDir::uturn) {
            const auto td = ((s.next_turn_degree % 360) + 360) % 360;
            return td > 180 && td < 360;
        }
        return is_left(s.next_dir);
    default:
        return is_left(s.next_dir);
    }
}

// the arrow box: in the corner the app found the route covers less (north-up,
// curved ramps), else on the side away from the turn
auto box_on_right(const UiState& s) -> bool {
    return s.panel_box_side != 0 ? s.panel_box_side > 0 : turns_left(s);
}

// a short description when Valhalla gives no junction / road / direction name
auto maneuver_phrase(const UiState& s) -> std::string {
    const auto side = is_left(s.next_dir) ? "左" : is_right(s.next_dir) ? "右"
                                                                        : "";
    switch(s.next_type) {
    case ManeuverType::exit:
        return std::string("出口 ") + (*side != 0 ? side : "左") + "方向";
    case ManeuverType::fork:
        return *side != 0 ? std::string("分岐 ") + side + "方向" : std::string("分岐 直進");
    case ManeuverType::merge:
        return "合流";
    case ManeuverType::roundabout:
        return "ロータリー";
    case ManeuverType::destination:
        return "目的地";
    default:
        break;
    }
    switch(s.next_dir) {
    case TurnDir::slight_left:
        return "左方向";
    case TurnDir::left:
        return "左折";
    case TurnDir::sharp_left:
        return "左後方";
    case TurnDir::slight_right:
        return "右方向";
    case TurnDir::right:
        return "右折";
    case TurnDir::sharp_right:
        return "右後方";
    case TurnDir::uturn:
        return "Uターン";
    default:
        return "直進";
    }
}
} // namespace

auto Ui::panel_arrow_rect(const UiState& s, const int w, const int h) -> FRect {
    const auto m = panel_map_rect(w, h);
    const auto x = box_on_right(s) ? m.x + m.w - 76 : m.x + 4;
    return FRect{x, m.y + 4, 72, 72};
}

// under the arrow box, so the other corner stays clear for the route / car
auto Ui::panel_tag_rect(const UiState& s, const int w, const int h) -> FRect {
    const auto a  = panel_arrow_rect(s, w, h);
    const auto tw = 34.f;
    const auto x  = box_on_right(s) ? a.x + a.w - tw : a.x;
    return FRect{x, a.y + a.h + 3, tw, 19};
}

auto Ui::chrome_rects(const UiState& s, const int w, const int h) const -> std::vector<FRect> {
    auto v = std::vector<FRect>();
    v.push_back({float(w) - status_w, 0, status_w, status_h});
    v.push_back({0, float(h) - band_h, float(w), band_h});
    if(panel_open(s)) {
        v.push_back(panel_rect(w, h));
    }
    if(s.routing || s.rerouting || s.off_route || s.rerouted || !s.error.empty()) {
        const auto cx = panel_open(s) ? w * 0.75f : w * 0.5f;
        v.push_back({cx - 110, status_h + 2, 220, 30});
    }
    if(s.arrived) {
        v.push_back({w / 2.f - 125, status_h + 8, 250, 60});
    }
    return v;
}

auto Ui::draw(const Renderer& r, TextCache& text, const UiState& s, const int w, const int h,
              const std::function<void(FRect)>& draw_panel_map) -> void {
    if(panel_open(s)) {
        draw_enlarge_panel(r, text, s, w, h, draw_panel_map);
    }
    draw_info_band(r, text, s, w, h);
    draw_status(r, text, s, w, h);
    draw_notices(r, text, s, w, h);
}

auto Ui::draw_notices(const Renderer& r, TextCache& text, const UiState& s, const int w, const int h) -> void {
    (void)h;
    // one pill under the status strip, centred over the live map
    auto msg = std::string();
    auto col = colors::cyan;
    if(!s.error.empty()) {
        msg = "経路が見つかりません";
        col = colors::orange;
    } else if(s.rerouting) {
        msg = "再探索中…";
    } else if(s.routing) {
        msg = "探索中…";
    } else if(s.off_route) {
        msg = "ルートを外れました";
        col = colors::orange;
    } else if(s.rerouted) {
        msg = "新しいルートで案内します";
        col = colors::green;
    }
    if(!msg.empty()) {
        const auto cx = panel_open(s) ? w * 0.75f : w * 0.5f;
        const auto tw = float(text.width(FontSize::sm, msg));
        const auto bw = tw + 20;
        const auto by = status_h + 4;
        const auto bh = 24.f;
        r.fill_rect(cx - bw / 2, by, bw, bh, colors::band_bg);
        r.fill_rect(cx - bw / 2, by + bh - 2, bw, 2, col);
        text.draw(FontSize::sm, msg, cx, text_top(FontSize::sm, by + bh / 2 - 1), Align::center, col);
    }
    if(s.arrived) {
        const auto msg = std::string("到着しました");
        const auto tw  = float(text.width(FontSize::lg, msg));
        const auto bw  = tw + 70;
        const auto bh  = 56.f;
        const auto bx  = (w - bw) / 2;
        // high on the map: the car sits at 0.74 (heading-up) or the middle (north-up) of the map area
        const auto by = status_h + 10;
        r.fill_rect(bx, by, bw, bh, colors::band_bg);
        r.fill_rect(bx, by, bw, 3, colors::green);
        r.fill_rect(bx, by + bh - 3, bw, 3, colors::green);
        draw_maneuver_icon(batch, bx + 30, by + bh / 2, 38, ManeuverType::destination, TurnDir::none, 0);
        batch.flush(r);
        text.draw(FontSize::lg, msg, bx + 56, text_top(FontSize::lg, by + bh / 2), Align::left, colors::green);
    }
}

auto Ui::draw_info_band(const Renderer& r, TextCache& text, const UiState& s, const int w, const int h) -> void {
    const auto by = float(h) - band_h;
    const auto cy = by + band_h / 2 + 1;
    r.fill_rect(0, by, float(w), band_h, colors::band_bg);
    r.fill_rect(0, by, float(w), 2, colors::dim);

    // label (xs) followed by a value (md) on the same visual centre line
    const auto pair = [&](const float x, const std::string& label, const std::string& value) {
        text.draw(FontSize::xs, label, x, text_top(FontSize::xs, cy + 2), Align::left, colors::sub);
        text.draw(FontSize::md, value, x + text.width(FontSize::xs, label) + 4, text_top(FontSize::md, cy), Align::left, colors::txt);
    };

    if(!s.has_route) {
        text.draw(FontSize::sm, s.routing ? "探索中…" : "ルートなし", 10, text_top(FontSize::sm, cy), Align::left, colors::sub);
    } else if(s.arrived) {
        text.draw(FontSize::sm, "目的地に到着", 10, text_top(FontSize::sm, cy), Align::left, colors::green);
    } else {
        // left: next maneuver icon + distance
        // (off the route the next maneuver's distance means nothing: greyed out)
        draw_maneuver_icon(batch, 16, cy, 26, s.next_type, s.next_dir, s.next_turn_degree, !s.off_route);
        batch.flush(r);
        text.draw(FontSize::md, s.off_route ? std::string("--") : fmt_distance(s.dist_to_next_m), 34, text_top(FontSize::md, cy), Align::left,
                  s.off_route ? colors::sub : colors::txt);
        // centre: remaining distance + ETA
        pair(128, "残り", fmt_distance(s.remaining_m));
        pair(248, "到着", fmt_clock(s.eta_clock_sec));
    }

    // right: speed
    auto spd = std::array<char, 16>();
    std::snprintf(spd.data(), spd.size(), "%d", int(std::round(s.speed_mps * 3.6)));
    text.draw(FontSize::lg, spd.data(), w - 40.f, text_top(FontSize::lg, cy), Align::right, colors::txt);
    text.draw(FontSize::xs, "km/h", w - 4.f, text_top(FontSize::xs, cy + 3), Align::right, colors::sub);
}

auto Ui::draw_enlarge_panel(const Renderer& r, TextCache& text, const UiState& s, const int w, const int h,
                            const std::function<void(FRect)>& draw_panel_map) -> void {
    const auto p = panel_rect(w, h);
    const auto m = panel_map_rect(w, h);
    r.fill_rect(p.x, p.y, p.w, p.h, colors::panel_bg);

    // enlarged map around the maneuver point (drawn by the app)
    if(draw_panel_map) {
        const auto clip = Rect{int(m.x), int(m.y), int(m.w), int(m.h)};
        r.clip(&clip);
        draw_panel_map(m);
        r.clip(nullptr);
    } else {
        r.fill_rect(m.x, m.y, m.w, m.h, colors::panel_fg);
    }
    r.fill_rect(m.x, m.y + m.h - 2, m.w, 2, colors::dim);

    // big maneuver icon at the map's top-left
    const auto ab = panel_arrow_rect(s, w, h);
    r.fill_rect(ab.x, ab.y, ab.w, ab.h, colors::band_bg);
    draw_maneuver_icon(batch, ab.x + ab.w / 2, ab.y + ab.h / 2, 64, s.next_type, s.next_dir, s.next_turn_degree);
    batch.flush(r);
    if(s.next_is_highway) {
        const auto tg = panel_tag_rect(s, w, h);
        r.fill_rect(tg.x, tg.y, tg.w, tg.h, colors::band_bg);
        text.draw(FontSize::xs, "高速", tg.x + tg.w / 2, text_top(FontSize::xs, tg.y + tg.h / 2), Align::center, colors::orange);
    }

    // row 1: countdown distance + bar
    const auto tx   = p.x + 8;
    const auto tmax = int(p.w - 16);
    const auto r1   = m.y + m.h + 19;
    const auto dist = fmt_distance(s.dist_to_next_m);
    text.draw(FontSize::lg, dist, tx, text_top(FontSize::lg, r1), Align::left, colors::txt);
    {
        // countdown bar: full at the panel threshold (300 m / 1 km), empties at the point
        const auto full = s.next_is_highway ? 1000.0 : 300.0;
        const auto f    = float(std::clamp(s.dist_to_next_m / full, 0.0, 1.0));
        const auto bx   = tx + std::max(84.f, float(text.width(FontSize::lg, dist)) + 10);
        const auto bw   = p.x + p.w - 10 - bx;
        if(bw > 20) {
            r.fill_rect(bx, r1 - 4, bw, 8, colors::dim);
            r.fill_rect(bx, r1 - 4, bw * f, 8, colors::arrow);
        }
    }

    // rows 2-3: 交差点名 (or JCT/IC) first, else the road; then the direction
    const auto r2 = r1 + 31;
    const auto r3 = r2 + 27;
    // a line that may start with a route-number shield; shrinks, then elides
    const auto name_line = [&](const float cy, const std::string& ref, const std::string& name, FontSize f, const Color col) {
        auto x = tx;
        if(!ref.empty()) {
            const auto sf = f == FontSize::md ? FontSize::sm : FontSize::xs;
            x += draw_shield(r, text, sf, ref, x, cy, ref.front() == 'E' || ref.front() == 'C') + 6;
        }
        if(name.empty() || name == ref) {
            return;
        }
        const auto avail = int(p.x + p.w - 8 - x);
        if(text.width(f, name) > avail && f != FontSize::xs) {
            f = f == FontSize::md ? FontSize::sm : FontSize::xs;
        }
        text.draw(f, text.fit(f, name, avail), x, text_top(f, cy), Align::left, col);
    };
    if(s.next_type == ManeuverType::destination) {
        name_line(r2, "", "目的地", FontSize::md, colors::txt);
    } else if(!s.next_junction.empty()) {
        name_line(r2, "", s.next_junction, FontSize::md, Color{255, 226, 150});
        if(!s.next_toward.empty()) {
            name_line(r3, "", s.next_toward + " 方面", FontSize::sm, colors::sub);
        } else {
            name_line(r3, s.next_ref, s.next_road, FontSize::sm, colors::sub);
        }
    } else if(!s.next_road.empty() || !s.next_ref.empty()) {
        name_line(r2, s.next_ref, s.next_road, FontSize::md, colors::txt);
        if(!s.next_toward.empty()) {
            name_line(r3, "", s.next_toward + " 方面", FontSize::sm, colors::sub);
        }
    } else if(!s.next_toward.empty()) {
        name_line(r2, "", s.next_toward + " 方面", FontSize::md, colors::txt);
        name_line(r3, "", maneuver_phrase(s), FontSize::sm, colors::sub);
    } else {
        // nothing named: say what to do
        name_line(r2, "", maneuver_phrase(s), FontSize::md, colors::txt);
    }
    (void)tmax;

    // divider between the panel and the live map on the right
    r.fill_rect(p.w - 2, 0, 2, p.h, colors::route);
}

auto Ui::draw_status(const Renderer& r, TextCache& text, const UiState& s, const int w, const int h) -> void {
    (void)h;
    // top-right: heading mode, search conditions, fast-forward, pause
    struct Chip {
        const char* label;
        bool        on;
    };
    auto chips = std::array<Chip, 6>();
    auto n     = size_t(0);
    auto mult  = std::array<char, 8>();
    chips[n++] = {s.north_up ? "N↑" : "進行↑", true};
    chips[n++] = {"有料", s.use_tolls};
    chips[n++] = {"曲", s.winding};
    chips[n++] = {"広", s.wide};
    if(s.speed_mult > 1.5) {
        std::snprintf(mult.data(), mult.size(), "×%d", int(s.speed_mult));
        chips[n++] = {mult.data(), true};
    }
    if(s.paused) {
        chips[n++] = {"停止中", true};
    }
    auto total = 6.f;
    for(auto i = size_t(0); i < n; i += 1) {
        total += float(text.width(FontSize::xs, chips[i].label)) + 8;
    }
    status_w      = total;
    const auto x0 = float(w) - total;
    r.fill_rect(x0, 0, total, status_h, colors::band_bg);
    auto x = x0 + 6;
    for(auto i = size_t(0); i < n; i += 1) {
        const auto cw  = float(text.width(FontSize::xs, chips[i].label));
        const auto col = chips[i].on ? (i >= 4 ? colors::orange : colors::cyan) : colors::off;
        text.draw(FontSize::xs, chips[i].label, x, text_top(FontSize::xs, status_h / 2 + 1), Align::left, col);
        if(!chips[i].on) {
            // off: struck through, so "off" doesn't rely on the colour alone
            r.fill_rect(x - 1, status_h / 2, cw + 2, 2, colors::off);
        }
        x += cw + 8;
    }
}

auto draw_icon_sheet(const Renderer& renderer, TextCache& text) -> void {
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
    renderer.vgrad(0, 0, canvas_w, canvas_h, colors::bg0, colors::bg1);
    auto b = GeomBatch();
    for(auto i = size_t(0); i < std::size(items); i += 1) {
        const auto cx = 40.f + float(i % 6) * 80.f;
        const auto cy = 38.f + float(i / 6) * 88.f;
        renderer.fill_rect(cx - 36, cy - 36, 72, 72, colors::band_bg);
        draw_maneuver_icon(b, cx, cy, 64, items[i].t, items[i].d, items[i].deg);
        b.flush(renderer);
        draw_maneuver_icon(b, cx + 26, cy + 44, 26, items[i].t, items[i].d, items[i].deg);
        b.flush(renderer);
        text.draw(FontSize::xs, items[i].label, cx - 36, cy + 36, Align::left, colors::txt);
    }
}
