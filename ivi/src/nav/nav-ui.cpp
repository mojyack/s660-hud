#include "nav-ui.hpp"

#include "../core/glass.hpp"
#include "../core/line-icons.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <optional>
#include <string_view>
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
// Valhalla's turn_degree (0..359, clockwise) as -179..180 (+ = right)
auto signed_degree(const int turn_degree) -> int {
    const auto d = ((turn_degree % 360) + 360) % 360;
    return d > 180 ? d - 360 : d;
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
    const auto td      = double(signed_degree(turn_degree));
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
        ip.shaft      = std::max(3.f, 11 * u);
        const auto c  = FPoint{0, -6};
        const auto R  = 24.f;
        const auto th = float(signed_degree(turn_degree)) * pi_f / 180.f;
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
            const auto sx = signed_degree(turn_degree) < 0 ? -1.f : 1.f;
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

namespace {
// centre what was queued into b since vertex `from` in box (its bounding box;
// scaled down to fit): the maneuver arrows reach out to one side of their centre
auto fit_geometry(GeomBatch& b, const size_t from, const FRect box) -> void {
    if(from >= b.v.size()) {
        return;
    }
    auto x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    for(auto i = from; i < b.v.size(); i += 1) {
        const auto p = b.v[i].position;
        x0 = std::min(x0, p.x), y0 = std::min(y0, p.y), x1 = std::max(x1, p.x), y1 = std::max(y1, p.y);
    }
    const auto k  = std::min({1.f, box.w / std::max(1.f, x1 - x0), box.h / std::max(1.f, y1 - y0)});
    const auto cx = (x0 + x1) / 2, cy = (y0 + y1) / 2;
    const auto tx = std::round(box.x + box.w / 2 - cx), ty = std::round(box.y + box.h / 2 - cy);
    for(auto i = from; i < b.v.size(); i += 1) {
        auto& p = b.v[i].position;
        p       = {cx + (p.x - cx) * k + tx, cy + (p.y - cy) * k + ty};
    }
}

} // namespace

auto draw_shield(const Renderer& r, TextCache& text, const FontSize f, const std::string& ref, const float x, const float cy, const bool expressway) -> float {
    const auto tw = float(text.width(f, ref));
    const auto h  = float(text.px(f) + 4);
    const auto w  = std::max(h, tw + 10);
    const auto bg = expressway ? Color{24, 110, 62} : Color{36, 78, 170};
    const auto y  = std::round(cy - h / 2);
    r.fill_rect(x, y, w, h, colors::txt);
    r.fill_rect(x + 2, y + 2, w - 4, h - 4, bg);
    text.draw_ink_centered(f, ref, std::round(x + w / 2), y + h / 2, colors::txt);
    return w;
}

// floating cards (core/glass.hpp): the panel on the left half above the band
auto Ui::panel_rect(const int w, const int h) -> FRect {
    constexpr auto m = glass::margin;
    return FRect{m, m, w / 2.f - m * 1.5f, float(h) - band_h - m * 3};
}

auto Ui::panel_map_rect(const int w, const int h) -> FRect {
    const auto p = panel_rect(w, h);
    return FRect{p.x + 4, p.y + 4, p.w - 8, panel_map_h};
}

namespace {
// does the maneuver lead off to the left (as the icon draws it)?
auto turns_left(const UiState& s) -> bool {
    switch(s.next_type) {
    case ManeuverType::exit:
        return is_left(s.next_dir) || s.next_dir == TurnDir::none || s.next_dir == TurnDir::straight;
    case ManeuverType::roundabout:
        return signed_degree(s.next_turn_degree) < 0;
    case ManeuverType::turn:
        return s.next_dir == TurnDir::uturn ? signed_degree(s.next_turn_degree) < 0 : is_left(s.next_dir);
    default:
        return is_left(s.next_dir);
    }
}

// the arrow box: in the corner the app found the route covers less (north-up,
// curved ramps), else on the side away from the turn
auto box_on_right(const UiState& s) -> bool {
    return s.panel_box_side != 0 ? s.panel_box_side > 0 : turns_left(s);
}
} // namespace

auto maneuver_phrase(const ManeuverType type, const TurnDir dir) -> std::string {
    const auto side = is_left(dir) ? "左" : is_right(dir) ? "右"
                                                          : "";
    switch(type) {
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
    switch(dir) {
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

auto Ui::chrome_rects(const int w, const int h) const -> std::vector<FRect> {
    auto v = std::vector<FRect>();
    v.push_back({float(w) - status_w, 0, status_w, status_h + 7 + 2 * glass::margin});
    v.push_back({0, float(h) - band_h - glass::margin, float(w), band_h + glass::margin});
    if(panel.t > 0) {
        auto p = panel_rect(w, h);
        p.w *= panel.value();
        v.push_back(p);
    }
    if(notice.t > 0) {
        const auto cx = w * (0.5f + 0.25f * panel.value());
        v.push_back({cx - 110, notice_y - 2, 220, 30});
    }
    if(enf.t > 0) {
        v.push_back(enf_tile_rect(w, h));
    }
    return v;
}

namespace {
auto notice_for(const UiState& s) -> Ui::Notice {
    if(!s.error.empty()) {
        return {"経路が見つかりません", colors::orange};
    } else if(s.positioning) {
        return {"測位中…", colors::cyan};
    } else if(s.rerouting) {
        return {"再探索中…", colors::cyan};
    } else if(s.joining) {
        return {"道路へ出てください", colors::cyan}; // also over a quiet search (research)
    } else if(s.routing) {
        return {"探索中…", colors::cyan};
    } else if(s.off_route) {
        return {"ルートを外れました", colors::orange};
    } else if(s.rerouted) {
        return {"新しいルートで案内します", colors::green};
    }
    return {};
}

// what the info band shows apart from the live numbers: a change crossfades
auto band_differs(const UiState& a, const UiState& b) -> bool {
    const auto mode = [](const UiState& u) {
        if(!u.has_route) {
            return u.positioning ? 4 : u.routing ? 1
                                                 : 0;
        }
        return u.arrived ? 2 : 3;
    };
    if(mode(a) != mode(b)) {
        return true;
    }
    return mode(a) == 3 && (a.next_type != b.next_type || a.next_dir != b.next_dir || a.next_turn_degree != b.next_turn_degree ||
                            a.off_route != b.off_route || a.joining != b.joining);
}

// a different point in the panel (a new search that keeps the same next point doesn't fade)
auto panel_differs(const UiState& a, const UiState& b) -> bool {
    return a.next_type != b.next_type || a.next_dir != b.next_dir || a.next_turn_degree != b.next_turn_degree ||
           a.next_is_highway != b.next_is_highway || box_on_right(a) != box_on_right(b) || a.next_junction != b.next_junction ||
           a.next_road != b.next_road || a.next_ref != b.next_ref || a.next_toward != b.next_toward ||
           (a.route_id == b.route_id && a.next_index != b.next_index);
}
} // namespace

auto Ui::update(const UiState& s, double dt) -> void {
    if(!started) {
        started = true;
        dt      = 10; // the first frame shows the state as it is
    }
    // enlarge panel: the content follows the state while open, crossfades to
    // the next point, and stays as it was while the panel slides out
    const auto open = panel_open(s);
    panel_s.follow(s, open, open && panel_differs(panel_s.cur, s), panel.t == 0, dt);
    panel.step(open, dt);

    band_s.update(s, band_differs(band_s.cur, s), dt);
    {
        // without a route the band shows no ETA: start each route at "計測中" without a fade
        const auto measuring = s.eta_clock_sec < 0;
        if(!s.has_route || s.arrived) {
            eta_s.reset(true);
        } else {
            eta_s.update(measuring, measuring != eta_s.cur, dt);
        }
        if(!measuring) {
            eta_last = s.eta_clock_sec;
        }
    }

    // the notice keeps its last text while it fades out
    const auto n = notice_for(s);
    notice_s.follow(n, n.msg != nullptr, n.msg != notice_s.cur.msg, notice.t == 0, dt);
    notice.step(n.msg != nullptr, dt);

    // enforcement tile: the content keeps its last state while it slides out
    enf_s.follow(s.enf, s.enf.active, s.enf.idx != enf_s.cur.idx, enf.t == 0, dt);
    enf.dur = s.enf.active ? 0.3f : 0.25f;
    enf.step(s.enf.active, dt);
    enf_over.step(s.enf.active && s.enf.over, dt);
    if(s.enf.beeps != enf_beeps) {
        enf_beeps = s.enf.beeps;
        enf_flash = 1;
    }
    enf_flash = std::max(0.f, enf_flash - float(dt) / 0.4f);

    auto mult = std::array<char, 8>();
    std::snprintf(mult.data(), mult.size(), "×%d", int(s.speed_mult));
    const char* const labels[] = {s.north_up ? "N↑" : "進行↑", "有料", "曲", "広", mult.data(), "停止中"};
    const bool        shown[]  = {true, true, true, true, s.speed_mult > 1.5, s.paused};
    const bool        on[]     = {true, s.use_tolls, s.winding, s.wide, true, true};
    for(auto i = size_t(0); i < chips.size(); i += 1) {
        auto& c = chips[i];
        c.label.follow(labels[i], shown[i], c.label.cur != labels[i], c.shown.t == 0, dt);
        c.shown.step(shown[i], dt);
        c.on.step(on[i], dt);
    }
}

auto Ui::draw(const Renderer& r, TextCache& text, const UiState& s, const int w, const int h,
              const std::function<void(FRect)>& draw_panel_map) -> void {
    if(panel.t > 0) {
        draw_enlarge_panel(r, text, w, h, draw_panel_map);
    }
    draw_info_band(r, text, s, w, h);
    draw_status(r, text, w);
    draw_notices(r, text, w);
    if(enf.t > 0) {
        draw_enf_tile(r, text, w, h);
    }
}

auto Ui::draw_notices(const Renderer& r, TextCache& text, const int w) -> void {
    // one pill under the status strip, centred over the live map: drops in
    // fading, rises fading out; a new text crossfades and the pill resizes
    if(notice.t == 0) {
        return;
    }
    const auto  v    = notice.value();
    const auto  k    = notice_s.k.value();
    const auto  out  = notice_s.out();
    const auto  in   = notice_s.in();
    const auto& cur  = notice_s.cur;
    const auto& prev = notice_s.prev.msg != nullptr ? notice_s.prev : cur;
    const auto  cx   = w * (0.5f + 0.25f * panel.value());
    const auto  tw   = lerp(float(text.width(FontSize::sm, prev.msg)), float(text.width(FontSize::sm, cur.msg)), k);
    const auto  bw   = std::round(tw + 20);
    const auto  bh   = 26.f;
    const auto  by   = std::round(notice_y - 8 * (1 - v));
    r.set_alpha(v);
    glass::panel(batch, std::round(cx - bw / 2 - 4), by, bw + 8, bh, bh / 2);
    batch.flush(r);
    if(out > 0) {
        r.set_alpha(v * out);
        text.draw(FontSize::sm, prev.msg, cx, text.ink_top(FontSize::sm, prev.msg, by + bh / 2), Align::center, prev.col);
    }
    r.set_alpha(v * in);
    text.draw(FontSize::sm, cur.msg, cx, text.ink_top(FontSize::sm, cur.msg, by + bh / 2), Align::center, cur.col);
    r.set_alpha(1);
}

auto Ui::draw_info_band(const Renderer& r, TextCache& text, const UiState& s, const int w, const int h) -> void {
    const auto by = float(h) - band_h - glass::margin;
    const auto cy = by + band_h / 2;
    glass::panel(batch, glass::margin, by, float(w) - 2 * glass::margin, band_h, band_h / 2);
    batch.flush(r);

    // everything sits on one line: the ink bottom of the speed digits, which
    // are centred in the band (labels, kana and the arrow end on it too)
    const auto bot = std::round(cy + text.ink_rows(FontSize::lg, "0123456789").second / 2.f -
                                text.ink_rows(FontSize::lg, "0123456789").first / 2.f);

    // the arrow / mode crossfades when it changes (the numbers just count)
    band_s.draw([&](const UiState& b, const float a) { draw_band_content(r, text, b, bot, a); });
    r.set_alpha(1);

    // right: speed (red while over the limit of the warned point)
    auto spd = std::array<char, 16>();
    std::snprintf(spd.data(), spd.size(), "%d", int(std::round(s.speed_mps * 3.6)));
    text.draw(FontSize::lg, spd.data(), w - 52.f, bot - text.ink_rows(FontSize::lg, "0123456789").second, Align::right,
              mix(colors::txt, colors::red, enf_over.value()));
    text.draw(FontSize::xs, "km/h", w - 18.f, bot - text.ink_rows(FontSize::xs, "kmh").second, Align::right, colors::sub);
}

auto Ui::draw_band_content(const Renderer& r, TextCache& text, const UiState& s, const float bot, const float alpha) -> void {
    r.set_alpha(alpha);
    // the top y that puts the ink bottom of `ref` on `bot`
    const auto on_bot = [&](const FontSize size, const std::string_view ref) { return bot - text.ink_rows(size, ref).second; };
    const auto vy     = on_bot(FontSize::md, "0123456789");
    const auto label  = [&](const float x, const std::string& l) {
        text.draw(FontSize::xs, l, x, on_bot(FontSize::xs, l), Align::left, colors::sub);
        return x + text.width(FontSize::xs, l) + 4;
    };
    const auto pair = [&](const float x, const std::string& l, const std::string& value) {
        text.draw(FontSize::md, value, label(x, l), vy, Align::left, colors::txt);
    };

    if(!s.has_route) {
        const auto* const msg = s.positioning ? "測位中…" : s.routing ? "探索中…"
                                                                      : "ルートなし";
        text.draw(FontSize::sm, msg, 22, on_bot(FontSize::sm, msg), Align::left, colors::sub);
    } else if(s.arrived) {
        text.draw(FontSize::sm, "目的地に到着", 22, on_bot(FontSize::sm, "目的地に到着"), Align::left, colors::green);
    } else {
        // left: next maneuver icon + distance
        // (off the route the next maneuver's distance means nothing: greyed out)
        // the arrow's ink ends 46 units (+ the outline) below its centre
        draw_maneuver_icon(batch, 28, bot - 13, 24, s.next_type, s.next_dir, s.next_turn_degree, !s.off_route && !s.joining);
        batch.flush(r);
        text.draw(FontSize::md, s.off_route || s.joining ? std::string("--") : fmt_distance(s.dist_to_next_m), 45, vy, Align::left,
                  s.off_route || s.joining ? colors::sub : colors::txt);
        // centre: remaining distance + ETA
        pair(136, "残り", fmt_distance(s.remaining_m));
        // the ETA crossfades between "計測中" and the clock (which then just counts)
        const auto vx = label(254, "到着");
        for(const auto measuring : {true, false}) {
            const auto a = (measuring == eta_s.cur ? eta_s.in() : 0.f) + (measuring == eta_s.prev && eta_s.prev != eta_s.cur ? eta_s.out() : 0.f);
            if(a <= 0) {
                continue;
            }
            r.set_alpha(alpha * a);
            if(measuring) {
                text.draw(FontSize::sm, "計測中", vx, on_bot(FontSize::sm, "計測中"), Align::left, colors::sub);
            } else {
                text.draw(FontSize::md, fmt_clock(s.eta_clock_sec >= 0 ? s.eta_clock_sec : eta_last), vx, vy, Align::left, colors::txt);
            }
        }
        r.set_alpha(alpha);
    }
}

auto Ui::draw_enlarge_panel(const Renderer& r, TextCache& text, const int w, const int h,
                            const std::function<void(FRect)>& draw_panel_map) -> void {
    // slides in from the left with the main map (and back out when it closes)
    const auto dx = std::round(-(w / 2.f) * (1 - panel.value()));
    auto       p  = panel_rect(w, h);
    auto       m  = panel_map_rect(w, h);
    p.x += dx;
    m.x += dx;
    glass::panel(batch, p.x, p.y, p.w, p.h, glass::radius + 2, 1, colors::panel_bg_glass);
    batch.flush(r);

    // enlarged map around the maneuver point (drawn by the app)
    if(draw_panel_map) {
        const auto x0   = std::max(0, int(m.x));
        const auto clip = Rect{x0, int(m.y), std::max(0, int(m.x + m.w) - x0), int(m.h)};
        r.clip(&clip);
        draw_panel_map(m);
        r.clip(nullptr);
        glass::round_corners(batch, m.x, m.y, m.w, m.h, glass::radius - 2, colors::panel_bg);
        batch.flush(r);
    } else {
        r.fill_rect(m.x, m.y, m.w, m.h, colors::panel_fg);
    }

    // the next point's arrow / distance / names crossfade in (the arrow box
    // stays, or fades over when it changes corner)
    const auto box = [&](const UiState& s, const float a) {
        auto ab = panel_arrow_rect(s, w, h);
        r.set_alpha(a);
        glass::panel(batch, ab.x + dx, ab.y, ab.w, ab.h, glass::radius);
        batch.flush(r);
    };
    const auto moved = panel_arrow_rect(panel_s.prev, w, h).x != panel_arrow_rect(panel_s.cur, w, h).x;
    if(panel_s.k.t < 1 && moved) {
        box(panel_s.prev, 1 - panel_s.k.value());
    }
    box(panel_s.cur, panel_s.k.t < 1 && moved ? panel_s.k.value() : 1.f);
    panel_s.draw([&](const UiState& ps, const float a) {
        r.set_alpha(a);
        draw_panel_content(r, text, ps, w, h, dx);
    });
    r.set_alpha(1);
}

auto Ui::draw_panel_content(const Renderer& r, TextCache& text, const UiState& s, const int w, const int h, const float dx) -> void {
    auto p = panel_rect(w, h);
    auto m = panel_map_rect(w, h);
    p.x += dx;
    m.x += dx;

    // big maneuver icon in a top corner of the map
    auto ab = panel_arrow_rect(s, w, h);
    ab.x += dx;
    const auto v0 = batch.v.size();
    draw_maneuver_icon(batch, ab.x + ab.w / 2, ab.y + ab.h / 2, 64, s.next_type, s.next_dir, s.next_turn_degree);
    fit_geometry(batch, v0, {ab.x + 8, ab.y + 8, ab.w - 16, ab.h - 16});
    batch.flush(r);
    if(s.next_is_highway) {
        auto tg = panel_tag_rect(s, w, h);
        tg.x += dx;
        glass::panel(batch, tg.x, tg.y, tg.w, tg.h, tg.h / 2);
        batch.flush(r);
        text.draw(FontSize::xs, "高速", tg.x + tg.w / 2, text.center_top(FontSize::xs, tg.y + tg.h / 2), Align::center, colors::orange);
    }

    // row 1: countdown distance + bar
    const auto tx   = p.x + 10;
    const auto r1   = m.y + m.h + 18;
    const auto dist = fmt_distance(s.dist_to_next_m);
    text.draw(FontSize::lg, dist, tx, text.center_top(FontSize::lg, r1), Align::left, colors::txt);
    {
        // countdown bar: full at the panel threshold (300 m / 1 km), empties at the point
        const auto full = s.next_is_highway ? 1000.0 : 300.0;
        const auto f    = float(std::clamp(s.dist_to_next_m / full, 0.0, 1.0));
        const auto bx   = tx + std::max(84.f, float(text.width(FontSize::lg, dist)) + 10);
        const auto bw   = p.x + p.w - 10 - bx;
        if(bw > 20) {
            batch.round_rect(bx, r1 - 3, bw, 6, 3, colors::dim);
            if(bw * f >= 1) {
                batch.round_rect(bx, r1 - 3, bw * f, 6, std::min(3.f, bw * f / 2), colors::arrow);
            }
            batch.flush(r);
        }
    }

    // rows 2-3: 交差点名 (or JCT/IC) first, else the road; then the direction
    const auto r2 = r1 + 29;
    const auto r3 = r2 + 25;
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
        const auto avail = int(p.x + p.w - 10 - x);
        if(text.width(f, name) > avail && f != FontSize::xs) {
            f = f == FontSize::md ? FontSize::sm : FontSize::xs;
        }
        text.draw(f, text.fit(f, name, avail), x, text.center_top(f, cy), Align::left, col);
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
        name_line(r3, "", maneuver_phrase(s.next_type, s.next_dir), FontSize::sm, colors::sub);
    } else {
        // nothing named: say what to do
        name_line(r2, "", maneuver_phrase(s.next_type, s.next_dir), FontSize::md, colors::txt);
    }
}

namespace {
// the status pill's icon for a chip label (none: the label is drawn as text: dev chips)
auto chip_icon(const std::string_view l) -> std::optional<LineIcon> {
    constexpr auto map = std::array<std::pair<std::string_view, LineIcon>, 5>{{
        {"進行↑", LineIcon::heading_up},
        {"N↑", LineIcon::north_up},
        {"有料", LineIcon::toll},
        {"曲", LineIcon::winding},
        {"広", LineIcon::wide},
    }};
    for(const auto& [k, v] : map) {
        if(k == l) {
            return v;
        }
    }
    return std::nullopt;
}
} // namespace

auto Ui::draw_status(const Renderer& r, TextCache& text, const int w) -> void {
    // top-right: heading mode, search conditions (icons), fast-forward, pause
    // (dev: text). A chip that comes or goes fades while the pill resizes; a new
    // label crossfades; on / off fades the colour and the slash over the icon.
    constexpr auto icon_px = 20;
    const auto     label_w = [&](const std::string& l) {
        return chip_icon(l) ? float(icon_px) : float(text.width(FontSize::xs, l));
    };
    const auto chip_w = [&](const Chip& c) {
        return lerp(label_w(c.label.prev), label_w(c.label.cur), c.label.k.value());
    };
    auto total = 10.f; // 9 px padding each side, chips 8 apart
    for(const auto& c : chips) {
        total += (chip_w(c) + 8) * c.shown.value();
    }
    total         = std::round(total);
    status_w      = total + glass::margin;
    const auto x0 = float(w) - glass::margin - total;
    const auto y0 = glass::margin;
    const auto ph = status_h + 7; // 26
    const auto cy = y0 + ph / 2;
    glass::panel(batch, x0, y0, total, ph, ph / 2);
    batch.flush(r);
    auto x = x0 + 9;
    for(auto i = size_t(0); i < chips.size(); i += 1) {
        const auto& c = chips[i];
        if(c.shown.t == 0) {
            continue;
        }
        const auto sv  = c.shown.value();
        const auto cw  = chip_w(c);
        const auto on  = c.on.value();
        const auto col = mix(colors::off, i >= 4 ? colors::orange : colors::cyan, on);
        const auto lx  = std::round(x);
        c.label.draw([&](const std::string& l, const float a) {
            if(const auto icon = chip_icon(l)) {
                draw_line_icon(r, *icon, icon_px, lx + icon_px / 2.f, cy, with_a(col, sv * a));
            } else {
                r.set_alpha(sv * a);
                text.draw(FontSize::xs, l, lx, text.ink_top(FontSize::xs, l, cy), Align::left, col);
                r.set_alpha(1);
            }
        });
        if(on < 1) {
            // off: slashed (a gap cut around the slash), so "off" doesn't rely on the colour alone
            draw_line_icon(r, LineIcon::slash_gap, icon_px, lx + icon_px / 2.f, cy, with_a(with_a(glass::fill, 255.f / glass::fill.a), sv * (1 - on)));
            draw_line_icon(r, LineIcon::slash, icon_px, lx + icon_px / 2.f, cy, with_a(colors::off, sv * (1 - on)));
        }
        x += (cw + 8) * sv;
    }
}

// ---- enforcement points (docs/enforcement.md) ----

auto enf_color(const EnfKind kind) -> Color {
    switch(kind) {
    case EnfKind::orbis:
        return colors::enf_fixed;
    case EnfKind::nsystem:
    case EnfKind::tunnel:
        return colors::sub;
    default:
        return colors::enf_past;
    }
}

auto enf_name(const EnfKind kind) -> const char* {
    switch(kind) {
    case EnfKind::orbis:
        return "オービス";
    case EnfKind::nsystem:
        return "Nシステム";
    case EnfKind::tunnel:
        return "トンネル";
    case EnfKind::rat:
        return "取締り";
    case EnfKind::check:
        return "検問";
    case EnfKind::mobile:
        return "移動式";
    }
    return "";
}

namespace {
// camera glyph (~11x8) centred on (cx,cy); `hole` is the lens colour
template <class B>
auto camera(B& b, const float cx, const float cy, const Color c, const Color hole) -> void {
    b.round_rect(cx - 5.5f, cy - 3.5f, 11, 8, 1.5f, c);
    b.rect(cx - 2.5f, cy - 5.5f, 5, 2.5f, c);
    b.disc({cx, cy + 0.6f}, 2.4f, hole, 12);
}

auto enf_letter(const EnfKind kind) -> const char* {
    switch(kind) {
    case EnfKind::rat:
        return "取";
    case EnfKind::check:
        return "検";
    case EnfKind::nsystem:
        return "N";
    case EnfKind::tunnel:
        return "T";
    default:
        return nullptr; // a camera
    }
}
} // namespace

namespace {
// enf_icon_shape() into a GeomBatch (GPU, whole px) or a SpriteCanvas
template <class B>
auto icon_shape(B& b, const EnfKind kind, const float cx, const float cy) -> void {
    switch(kind) {
    case EnfKind::orbis:
        // red rounded square, white rim, white camera
        b.round_rect(cx - 9, cy - 9, 18, 18, 4, colors::txt);
        b.round_rect(cx - 7, cy - 7, 14, 14, 2.5f, colors::enf_fixed);
        camera(b, cx, cy, colors::txt, colors::enf_fixed);
        break;
    case EnfKind::nsystem:
    case EnfKind::tunnel:
        b.round_rect(cx - 7, cy - 7, 14, 14, 3, colors::sub);
        b.round_rect(cx - 5.5f, cy - 5.5f, 11, 11, 2, colors::enf_grey);
        break;
    default:
        // past places: dark disc in an orange ring
        b.disc({cx, cy}, 10, colors::enf_past, 20);
        b.disc({cx, cy}, 8, colors::enf_dark, 20);
        if(kind == EnfKind::mobile) {
            camera(b, cx, cy, colors::enf_past, colors::enf_dark);
        }
        break;
    }
}

// the GeomBatch shapes rasterized on the CPU with 4x4 supersampling into a
// premultiplied RGBA float image (pixel (i, j) covers [i, i + 1) x [j, j + 1))
struct SpriteCanvas {
    static constexpr auto ss = 4;

    int                               w, h;
    std::vector<std::array<float, 4>> px;

    template <class F>
    auto fill(const float x0, const float y0, const float x1, const float y1, const Color c, const F inside) -> void {
        const auto f = c.fcolor();
        for(auto j = std::max(0, int(std::floor(y0))); j < std::min(h, int(std::ceil(y1))); j += 1) {
            for(auto i = std::max(0, int(std::floor(x0))); i < std::min(w, int(std::ceil(x1))); i += 1) {
                auto n = 0;
                for(auto sj = 0; sj < ss; sj += 1) {
                    for(auto si = 0; si < ss; si += 1) {
                        n += inside(i + (si + .5f) / ss, j + (sj + .5f) / ss) ? 1 : 0;
                    }
                }
                const auto a = f.a * float(n) / (ss * ss);
                auto&      d = px[size_t(j * w + i)];
                d            = {f.r * a + d[0] * (1 - a), f.g * a + d[1] * (1 - a), f.b * a + d[2] * (1 - a), a + d[3] * (1 - a)};
            }
        }
    }
    auto rect(const float x, const float y, const float rw, const float rh, const Color c) -> void {
        fill(x, y, x + rw, y + rh, c, [](float, float) { return true; });
    }
    auto round_rect(const float x, const float y, const float rw, const float rh, const float r, const Color c) -> void {
        fill(x, y, x + rw, y + rh, c, [=](const float p, const float q) {
            const auto dx = std::max({x + r - p, p - (x + rw - r), 0.f});
            const auto dy = std::max({y + r - q, q - (y + rh - r), 0.f});
            return dx * dx + dy * dy <= r * r;
        });
    }
    auto disc(const FPoint c, const float r, const Color col, int = 0) -> void {
        fill(c.x - r, c.y - r, c.x + r, c.y + r, col, [=](const float p, const float q) {
            return (p - c.x) * (p - c.x) + (q - c.y) * (q - c.y) <= r * r;
        });
    }
};
} // namespace

auto enf_icon_shape(GeomBatch& b, const EnfKind kind, const float cx, const float cy) -> void {
    icon_shape(b, kind, cx, cy);
}

auto enf_icon_sheet() -> std::vector<uint8_t> {
    auto c = SpriteCanvas{enf_cell * enf_kinds, enf_cell, {}};
    c.px.resize(size_t(c.w * c.h));
    for(auto k = 0; k < enf_kinds; k += 1) {
        icon_shape(c, EnfKind(k + 1), float(k * enf_cell + enf_cell / 2), float(enf_cell / 2));
    }
    // straight alpha for the texture; a transparent texel takes the colour of
    // the nearest covered one (within 3 px, same cell) so the filtered edges
    // don't darken towards black
    const auto straight = [&](const int x, const int y) -> std::array<float, 4> {
        const auto& p = c.px[size_t(y * c.w + x)];
        return p[3] > 0 ? std::array<float, 4>{p[0] / p[3], p[1] / p[3], p[2] / p[3], p[3]} : p;
    };
    auto out = std::vector<uint8_t>(c.px.size() * 4);
    for(auto y = 0; y < c.h; y += 1) {
        for(auto x = 0; x < c.w; x += 1) {
            auto p = straight(x, y);
            if(p[3] == 0) {
                auto best = 99;
                for(auto dy = -3; dy <= 3; dy += 1) {
                    for(auto dx = -3; dx <= 3; dx += 1) {
                        const auto nx = x + dx, ny = y + dy;
                        if(nx / enf_cell != x / enf_cell || nx < 0 || ny < 0 || nx >= c.w || ny >= c.h || dx * dx + dy * dy >= best) {
                            continue;
                        }
                        if(const auto q = straight(nx, ny); q[3] > 0) {
                            best = dx * dx + dy * dy;
                            p    = {q[0], q[1], q[2], 0};
                        }
                    }
                }
            }
            const auto o = size_t(y * c.w + x) * 4;
            for(auto ch = 0; ch < 4; ch += 1) {
                out[o + size_t(ch)] = uint8_t(std::lround(std::clamp(p[size_t(ch)], 0.f, 1.f) * 255));
            }
        }
    }
    return out;
}

auto enf_icon_letter(TextCache& text, const EnfKind kind, const float cx, const float cy, const bool subpx) -> void {
    if(const auto l = enf_letter(kind)) {
        text.draw_centered(FontSize::xsb, l, cx, cy, enf_color(kind), subpx);
    }
}

auto Ui::enf_tile_rect(const int w, const int h) -> FRect {
    // bottom right of the live map, above the speed (the same with the panel open)
    return {float(w) - enf_tile_w - glass::margin, float(h) - band_h - enf_tile_h - glass::margin * 3, enf_tile_w, enf_tile_h};
}

auto Ui::draw_enf_content(const Renderer& r, TextCache& text, const UiState::Enf& e, const FRect box) -> void {
    const auto cx  = box.x + box.w / 2;
    const auto col = enf_color(e.kind);
    // kind icon
    enf_icon_shape(batch, e.kind, cx, box.y + 15);
    // speed-limit sign (white, red ring) or, unknown, the kind's name
    const auto sy = box.y + 48;
    if(e.limit_kmh > 0) {
        // red ring, white face: stacked discs (fans have no seams; a ring of
        // quads, or a sub-pixel white rim, showed as dots on the edge)
        batch.disc({cx, sy}, 21, colors::enf_fixed, 32);
        batch.disc({cx, sy}, 16.5f, colors::txt, 32);
    }
    batch.flush(r);
    enf_icon_letter(text, e.kind, cx, box.y + 15);
    if(e.limit_kmh > 0) {
        auto num = std::array<char, 8>();
        std::snprintf(num.data(), num.size(), "%d", int(e.limit_kmh));
        const auto f = e.limit_kmh >= 100 ? FontSize::smb : FontSize::mdb;
        text.draw_ink_centered(f, num.data(), cx, sy, colors::sign_blue);
    } else {
        text.draw(FontSize::xs, enf_name(e.kind), cx, text.center_top(FontSize::xs, sy), Align::center, col);
    }
    // remaining distance and its gauge (full at the start, empty at the point)
    text.draw(FontSize::mdb, fmt_distance(e.dist_m), cx, text.center_top(FontSize::mdb, box.y + 81), Align::center, colors::txt);
    const auto gw = (box.w - 2 * glass::radius) * std::clamp(e.frac, 0.f, 1.f);
    batch.round_rect(box.x + glass::radius, box.y + box.h - 6, box.w - 2 * glass::radius, 3, 1.5f, colors::dim);
    if(gw >= 1) {
        batch.round_rect(box.x + glass::radius, box.y + box.h - 6, gw, 3, std::min(1.5f, gw / 2), col);
    }
    batch.flush(r);
}

auto Ui::draw_enf_tile(const Renderer& r, TextCache& text, const int w, const int h) -> void {
    // slides in from 24 px to the right while fading in; out the same way
    const auto v   = enf.value();
    auto       box = enf_tile_rect(w, h);
    box.x          = std::round(box.x + 24 * (1 - v));
    r.set_alpha(v);
    if(enf_flash > 0) {
        // each sound while over the limit: the card's edge lights up (2 px under the card)
        batch.round_rect(box.x - 1, box.y - 1, box.w + 2, box.h + 2, glass::radius + 1, with_a(colors::txt, enf_flash));
    }
    glass::panel(batch, box.x, box.y, box.w, box.h, glass::radius);
    batch.flush(r);
    // another point: the content crossfades
    if(enf_s.out() > 0 && enf_s.prev.active) {
        r.set_alpha(v * enf_s.out());
        draw_enf_content(r, text, enf_s.prev, box);
    }
    r.set_alpha(v * (enf_s.prev.active ? enf_s.in() : 1.f));
    draw_enf_content(r, text, enf_s.cur, box);
    r.set_alpha(1);
}
