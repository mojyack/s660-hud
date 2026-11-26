#include "renderer.hpp"
#include "../../core/time.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

// Map style and drawing. All sizes are logical px on the 480x272 canvas;
// §2-8: lines >= 2px, roads >= 3px, text >= 12px.

namespace {
using nmap::LabelKind;
using nmap::LineKind;

// ---- palette (always dark; roads bright but below the route's contrast) ----
constexpr auto land_col  = Color{11, 18, 31};
constexpr auto water_col = Color{22, 46, 82};
constexpr auto rail_col  = Color{112, 104, 140};
constexpr auto halo_col  = Color{3, 6, 12};

struct RoadStyle {
    float gw; // ground width (m) -> px = gw / mpp, clamped to [minw, maxw]
    float minw;
    float maxw;
    Color fill;
    Color casing;
};

// indexed by LineKind (river/rail entries unused)
constexpr auto road_styles = std::array<RoadStyle, size_t(LineKind::count)>{{
    {0, 0, 0, {}, {}},                           // river
    {0, 0, 0, {}, {}},                           // rail
    {5, 3.0f, 5, {66, 76, 94}, {4, 7, 13}},      // service
    {8, 3.0f, 8, {96, 107, 124}, {4, 7, 13}},    // minor
    {11, 3.0f, 9, {126, 134, 147}, {4, 7, 13}},  // tertiary
    {13, 3.5f, 10, {146, 150, 156}, {4, 7, 13}}, // secondary
    {16, 4.0f, 12, {172, 168, 142}, {6, 7, 8}},  // primary
    {19, 4.0f, 13, {196, 174, 106}, {12, 9, 2}}, // trunk
    {22, 4.5f, 14, {212, 142, 66}, {40, 20, 2}}, // motorway
}};

// above this scale roads are drawn thin and without casing (overview maps)
constexpr auto overview_mpp = 60.0;
// service roads are hidden above this scale (dense, and the bulk of the vertices)
constexpr auto service_max_mpp = 6.0;
// below this scale bridges are layered over the roads they cross
constexpr auto bridge_mpp = 8.0;

auto road_width(const LineKind k, const uint8_t flags, const double mpp) -> float {
    const auto& s = road_styles[size_t(k)];
    auto        w = std::clamp(float(s.gw / mpp), s.minw, s.maxw);
    if(mpp > overview_mpp) {
        w = k == LineKind::motorway ? 4.0f : k == LineKind::trunk ? 3.5f
                                                                  : 3.0f;
    }
    if(flags & nmap::line_link) {
        w = std::max(3.0f, w * 0.75f);
    }
    return w;
}

// casing adds a dark rim on both sides (thin roads get >= 1px each side)
auto casing_width(const float w) -> float {
    return w + 2.f * std::max(1.0f, w * 0.12f);
}

// line passes, drawn in this order
enum Pass {
    pass_river = 0,
    pass_tunnel,
    pass_rail,
    pass_casing,
    pass_fill,
    pass_bridge_casing,
    pass_bridge_fill,
    pass_count,
};

auto is_bridge(const nmap::LineRec& l, const double mpp) -> bool {
    return mpp < bridge_mpp && ((l.flags & nmap::line_bridge) != 0 || l.layer > 8);
}

auto is_tunnel(const nmap::LineRec& l) -> bool {
    return (l.flags & nmap::line_tunnel) != 0 || l.layer < 8;
}

// which kinds does a pass draw (inclusive range)
auto pass_kinds(const int pass, LineKind& lo, LineKind& hi) -> void {
    switch(pass) {
    case pass_river:
        lo = hi = LineKind::river;
        return;
    case pass_rail:
        lo = hi = LineKind::rail;
        return;
    case pass_tunnel:
        lo = LineKind::rail;
        hi = LineKind::motorway;
        return;
    default:
        lo = LineKind::service;
        hi = LineKind::motorway;
        return;
    }
}

// style of line `l` in `pass`; false if the line is not drawn in this pass
auto line_style(const int pass, const nmap::LineRec& l, const double mpp, float& width, Color& col) -> bool {
    const auto kind = LineKind(l.kind);
    switch(pass) {
    case pass_river:
        width = std::clamp(float(12.0 / mpp), 2.0f, 5.0f);
        col   = water_col;
        return true;
    case pass_rail:
        if(is_tunnel(l)) {
            return false;
        }
        width = mpp < 6 ? 3.0f : 2.0f;
        col   = rail_col;
        return true;
    case pass_tunnel:
        if(!is_tunnel(l)) {
            return false;
        }
        if(kind == LineKind::rail) {
            width = 2.0f;
            col   = mix(rail_col, land_col, 0.55f);
        } else {
            width = road_width(kind, l.flags, mpp);
            col   = mix(road_styles[l.kind].fill, land_col, 0.6f);
        }
        return true;
    case pass_casing:
    case pass_fill:
    case pass_bridge_casing:
    case pass_bridge_fill: {
        if(is_tunnel(l)) {
            return false;
        }
        // service roads (parking aisles, driveways) only in the detailed view
        if(kind == LineKind::service && mpp > service_max_mpp) {
            return false;
        }
        const auto bridge_pass = pass == pass_bridge_casing || pass == pass_bridge_fill;
        if(is_bridge(l, mpp) != bridge_pass) {
            return false;
        }
        const auto w = road_width(kind, l.flags, mpp);
        if(pass == pass_casing || pass == pass_bridge_casing) {
            if(mpp > overview_mpp) {
                return false;
            }
            width = casing_width(w);
            col   = road_styles[l.kind].casing;
        } else {
            width = w;
            col   = road_styles[l.kind].fill;
        }
        return true;
    }
    default:
        return false;
    }
}

struct LabelStyle {
    FontSize font;
    Color    text;
};

auto label_style(const LabelKind k, const int level) -> LabelStyle {
    switch(k) {
    case LabelKind::city:
        return {level >= 3 ? FontSize::md : FontSize::sm, {238, 242, 250}};
    case LabelKind::town:
        return {FontSize::sm, {224, 230, 240}};
    case LabelKind::village:
        return {FontSize::xs, {196, 204, 216}};
    case LabelKind::suburb:
        return {FontSize::xs, {170, 182, 200}};
    case LabelKind::station:
        return {FontSize::xs, {214, 198, 255}};
    case LabelKind::road_ref:
        return {FontSize::xs, {245, 248, 255}};
    case LabelKind::junction:
        return {FontSize::xs, {255, 226, 150}};
    case LabelKind::road_name:
    default:
        return {FontSize::xs, {176, 186, 200}};
    }
}

auto shield_col(const uint8_t sub) -> Color {
    switch(LineKind(sub)) {
    case LineKind::motorway:
        return {28, 104, 64};
    case LineKind::trunk:
        return {36, 72, 150};
    default:
        return {64, 74, 92};
    }
}

// Placement priority (lower = placed first), or -1 to hide. Re-ranks the
// converter's ranks for a navigation display (task 07): in the detailed views
// what helps the driver is road numbers / names, stations, named junctions and
// the main place names, not the dense 町 / 丁目 (quarter / neighbourhood) grid.
auto label_priority(const LabelKind kind, const uint8_t rank, const uint8_t sub, const double mpp) -> int {
    const auto road = LineKind(sub);
    switch(kind) {
    case LabelKind::city:
        return 0;
    case LabelKind::town:
        return 1;
    case LabelKind::station:
        return rank <= 2 ? 2 : mpp < 5 ? 9
                                       : -1; // halts: only close in
    case LabelKind::junction:
        return mpp < 8 ? 3 : -1;
    case LabelKind::road_ref:
        return road >= LineKind::trunk ? 4 : road == LineKind::primary ? 5
                                         : road == LineKind::secondary ? 7
                                                                       : 8;
    case LabelKind::road_name:
        if(road == LineKind::motorway) {
            return 4;
        }
        if(road >= LineKind::primary) {
            return 6;
        }
        if(road >= LineKind::tertiary) {
            return 8;
        }
        return mpp < 3 ? 10 : -1;
    case LabelKind::village:
        return 7;
    case LabelKind::suburb:
        // rank 5 suburb, 6 quarter (町), 7 neighbourhood (丁目: never)
        return rank <= 5 ? 9 : rank == 6 ? 11
                                         : -1;
    default:
        return 12;
    }
}

// unit circles for round joins / caps
struct Circles {
    std::array<FPoint, 8>  c8;
    std::array<FPoint, 12> c12;
    std::array<FPoint, 16> c16;

    Circles() {
        for(auto i = 0; i < 8; i += 1) {
            c8[i] = {std::cos(i * 2 * pi_f / 8), std::sin(i * 2 * pi_f / 8)};
        }
        for(auto i = 0; i < 12; i += 1) {
            c12[i] = {std::cos(i * 2 * pi_f / 12), std::sin(i * 2 * pi_f / 12)};
        }
        for(auto i = 0; i < 16; i += 1) {
            c16[i] = {std::cos(i * 2 * pi_f / 16), std::sin(i * 2 * pi_f / 16)};
        }
    }
};

const auto circles = Circles();

constexpr auto flush_verts   = size_t(1) << 16;
constexpr auto max_labels    = 22;
constexpr auto max_areas     = 5;   // quarter / suburb names per view (they fill every block otherwise)
constexpr auto label_gap     = 5.f; // extra free space around each label box
constexpr auto sticky_margin = 3.f; // a label shown last frame may overlap this much before it is dropped
} // namespace

auto TileMap::open(const std::string& path) -> bool {
    err = reader.open(path);
    return err.empty();
}

auto TileMap::extent_sw() const -> LatLon {
    return mapns::to_latlon(mapns::MercPt{reader.header().minx, reader.header().miny});
}

auto TileMap::extent_ne() const -> LatLon {
    return mapns::to_latlon(mapns::MercPt{reader.header().maxx, reader.header().maxy});
}

auto TileMap::transform(const MapView& view, const int w, const int h) -> mapns::ViewTransform {
    const auto a = view.anchor(w, h);
    return mapns::ViewTransform::make(view.center, view.zoom_mpp, view.heading_deg, view.north_up, a.x, a.y);
}

auto TileMap::project(const MapView& view, const int w, const int h, const LatLon p) const -> FPoint {
    const auto s = transform(view, w, h).project(mapns::to_merc(p));
    return FPoint{s.x, s.y};
}

auto TileMap::flush(const Renderer& r) -> void {
    if(vbuf.empty()) {
        return;
    }
    stats.verts += vbuf.size();
    r.geometry(vbuf.data(), int(vbuf.size()), ibuf.empty() ? nullptr : ibuf.data(), int(ibuf.size()));
    vbuf.clear();
    ibuf.clear();
}

auto TileMap::disc(const FPoint c, const float radius, const FColor col) -> void {
    if(c.x + radius < clip_x0 || c.x - radius > clip_x1 || c.y + radius < clip_y0 || c.y - radius > clip_y1) {
        return;
    }
    const FPoint* unit = circles.c8.data();
    auto          n    = 8;
    if(radius > 5) {
        unit = circles.c16.data();
        n    = 16;
    } else if(radius > 2.5f) {
        unit = circles.c12.data();
        n    = 12;
    }
    const auto base = int(vbuf.size());
    vbuf.push_back(Vertex{c, col, {0, 0}});
    for(auto i = 0; i < n; i += 1) {
        vbuf.push_back(Vertex{{c.x + unit[i].x * radius, c.y + unit[i].y * radius}, col, {0, 0}});
    }
    for(auto i = 0; i < n; i += 1) {
        ibuf.push_back(base);
        ibuf.push_back(base + 1 + i);
        ibuf.push_back(base + 1 + (i + 1) % n);
    }
}

// thick polyline: one quad per segment, round discs at bends and ends
auto TileMap::stroke(const FPoint* const p, const size_t n, const float half, const FColor col, const bool caps) -> void {
    const auto x0  = clip_x0 - half;
    const auto y0  = clip_y0 - half;
    const auto x1  = clip_x1 + half;
    const auto y1  = clip_y1 + half;
    auto       pdx = 0.f, pdy = 0.f; // previous unit direction
    auto       prev = false;
    for(auto i = size_t(0); i + 1 < n; i += 1) {
        const auto a = p[i];
        const auto b = p[i + 1];
        if((a.x < x0 && b.x < x0) || (a.x > x1 && b.x > x1) || (a.y < y0 && b.y < y0) || (a.y > y1 && b.y > y1)) {
            prev = false;
            continue;
        }
        const auto dx  = b.x - a.x;
        const auto dy  = b.y - a.y;
        const auto len = std::sqrt(dx * dx + dy * dy);
        if(len < 1e-4f) {
            continue;
        }
        const auto ux = dx / len;
        const auto uy = dy / len;
        const auto nx = -uy * half;
        const auto ny = ux * half;
        // round join where the turn would leave a visible notch
        // (thin lines tolerate gentle bends without one: the gap is < 0.3px)
        if(prev && half >= 1.5f && (pdx * ux + pdy * uy) < (half < 3.f ? 0.95f : 0.995f)) {
            disc(a, half, col);
        }
        const auto base = int(vbuf.size());
        vbuf.push_back(Vertex{{a.x + nx, a.y + ny}, col, {0, 0}});
        vbuf.push_back(Vertex{{b.x + nx, b.y + ny}, col, {0, 0}});
        vbuf.push_back(Vertex{{b.x - nx, b.y - ny}, col, {0, 0}});
        vbuf.push_back(Vertex{{a.x - nx, a.y - ny}, col, {0, 0}});
        ibuf.insert(ibuf.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
        pdx  = ux;
        pdy  = uy;
        prev = true;
    }
    if(caps && n >= 2) {
        disc(p[0], half, col);
        disc(p[n - 1], half, col);
    }
}

// tile-local points -> screen, dropping points closer than 1px
auto TileMap::project_line(const VisTile& v, const nmap::LineRec& l) -> size_t {
    pts.clear();
    const auto* const src = v.t.pts + l.first;
    for(auto i = uint32_t(0); i < l.count; i += 1) {
        const auto q = src[i];
        const auto s = FPoint{v.ox + q.x * v.xx + q.y * v.yx, v.oy + q.x * v.xy + q.y * v.yy};
        if(!pts.empty() && i + 1 < l.count) {
            const auto dx = s.x - pts.back().x;
            const auto dy = s.y - pts.back().y;
            if(dx * dx + dy * dy < 1.0f) {
                continue;
            }
        }
        pts.push_back(s);
    }
    return pts.size();
}

auto TileMap::draw_lines_pass(const Renderer& r, const int pass, const double mpp) -> void {
    auto lo = LineKind::river, hi = LineKind::river;
    pass_kinds(pass, lo, hi);
    // kind-major across all tiles, so a high-class road in one tile is never
    // overdrawn by a lower one from the neighbouring tile
    for(auto k = int(lo); k <= int(hi); k += 1) {
        for(const auto& v : vis) {
            const auto n = v.t.hdr->line_count;
            // records are sorted by kind: binary search the kind's range
            const auto* const b  = v.t.lines;
            const auto* const e  = v.t.lines + n;
            const auto* const it = std::lower_bound(b, e, uint8_t(k), [](const nmap::LineRec& l, const uint8_t kk) { return l.kind < kk; });
            for(auto* l = it; l != e && l->kind == k; l += 1) {
                auto width = 0.f;
                auto col   = Color{};
                if(!line_style(pass, *l, mpp, width, col)) {
                    continue;
                }
                const auto np = project_line(v, *l);
                if(np < 2) {
                    continue;
                }
                stats.lines += 1;
                // bridge casings get butt ends so they don't notch the
                // ground road they connect to
                stroke(pts.data(), np, width / 2, col.fcolor(), pass != pass_bridge_casing);
                if(vbuf.size() > flush_verts) {
                    flush(r);
                }
            }
        }
    }
    flush(r);
}

// does the segment a-b pass through the rect (Liang-Barsky clip)?
static auto segment_hits_rect(const FPoint a, const FPoint b, const float x0, const float y0, const float x1, const float y1) -> bool {
    auto        t0 = 0.f, t1 = 1.f;
    const auto  dx   = b.x - a.x;
    const auto  dy   = b.y - a.y;
    const float p[4] = {-dx, dx, -dy, dy};
    const float q[4] = {a.x - x0, x1 - a.x, a.y - y0, y1 - a.y};
    for(auto i = 0; i < 4; i += 1) {
        if(p[i] == 0) {
            if(q[i] < 0) {
                return false;
            }
            continue;
        }
        const auto t = q[i] / p[i];
        if(p[i] < 0) {
            t0 = std::max(t0, t);
        } else {
            t1 = std::min(t1, t);
        }
        if(t0 > t1) {
            return false;
        }
    }
    return true;
}

template <class B>
static auto box_hits_polyline(const B& box, const std::vector<FPoint>& pl, const float hw) -> bool {
    const auto x0 = box.x0 - hw, y0 = box.y0 - hw, x1 = box.x1 + hw, y1 = box.y1 + hw;
    for(auto i = size_t(1); i < pl.size(); i += 1) {
        const auto a = pl[i - 1];
        const auto b = pl[i];
        if((a.x < x0 && b.x < x0) || (a.x > x1 && b.x > x1) || (a.y < y0 && b.y < y0) || (a.y > y1 && b.y > y1)) {
            continue;
        }
        if(segment_hits_rect(a, b, x0, y0, x1, y1)) {
            return true;
        }
    }
    return false;
}

// rough text box before the string has been shaped: CJK glyphs are ~1 em
// wide, ASCII ~0.6 em; line box ~1.45 em (Noto Sans CJK). Used only for the
// collision test of labels never measured, so no glyphs are rasterized for
// candidates that end up hidden.
static auto estimate_text(const FontSize f, const char* s, int& w, int& h) -> void {
    static constexpr float px[] = {13, 15, 20, 28, 36};
    const auto             em   = px[size_t(f)];
    auto                   ems  = 0.f;
    for(const auto* p = reinterpret_cast<const unsigned char*>(s); *p != 0; p += 1) {
        if(*p < 0x80) {
            ems += 0.6f;
        } else if((*p & 0xc0) != 0x80) {
            ems += 1.0f; // lead byte of a multibyte sequence
        }
    }
    w = int(std::ceil(ems * em));
    h = int(std::ceil(em * 1.45f));
}

// Choose the labels to draw. Runs BEFORE any map geometry is queued: shaping a
// new string uploads its new glyphs to the text atlas, and on a GPU
// renderer (v3d) that upload waits until everything queued so far has been
// rendered. Measured in the app: 4-50 ms per new string when done after the
// line passes, i.e. 0.5-1.8 s frames whenever the zoom level changed.
auto TileMap::place_labels(const int level, const double mpp) -> void {
    cands.clear();
    queue.clear();
    auto&      prev    = prev_ids[size_t(slot)];
    auto&      fade    = fades[size_t(slot)];
    const auto fade_of = [&](const uintptr_t id) {
        const auto it = std::lower_bound(fade.begin(), fade.end(), id, [](const LabelFade& f, const uintptr_t v) { return f.id < v; });
        return it != fade.end() && it->id == id ? it->a : 0.f;
    };
    for(const auto& v : vis) {
        for(auto i = uint32_t(0); i < v.t.hdr->label_count; i += 1) {
            const auto& l = v.t.labels[i];
            const auto  x = v.ox + l.x * v.xx + l.y * v.yx;
            const auto  y = v.oy + l.x * v.xy + l.y * v.yy;
            if(x < clip_x0 || y < clip_y0 || x > clip_x1 || y > clip_y1) {
                continue;
            }
            const auto prio = label_priority(LabelKind(l.kind), l.rank, l.sub, mpp);
            const auto id   = uintptr_t(&l);
            const auto a    = fade_of(id);
            if(prio < 0 && a <= 0) {
                continue;
            }
            const auto sticky = std::binary_search(prev.begin(), prev.end(), id);
            cands.push_back(Candidate{reader.str(l.name), x, y, LabelKind(l.kind), uint8_t(prio < 0 ? 255 : prio), l.sub, l.name, id, sticky,
                                      a, prio < 0, false});
        }
    }
    // deterministic priority: rank, then what was shown last frame, then the
    // string and the record itself (a total order: std::sort is not stable, and
    // ties between copies of the same text made the label jump between them)
    std::sort(cands.begin(), cands.end(), [](const Candidate& a, const Candidate& b) {
        if(a.rank != b.rank) {
            return a.rank < b.rank;
        }
        if(a.sticky != b.sticky) {
            return a.sticky;
        }
        return a.name != b.name ? a.name < b.name : a.id < b.id;
    });
    cur_ids.clear();
    cur_fades.clear();

    placed.clear();
    names.clear();
    auto count  = 0;
    auto areas  = 0;
    auto budget = new_label_budget > 0 ? new_label_budget : 1 << 30;

    for(auto& c : cands) {
        if(count >= max_labels) {
            break;
        }
        if(c.fading || c.str[0] == '\0') {
            continue;
        }
        if(c.kind == LabelKind::suburb && areas >= max_areas) {
            continue;
        }
        // municipal road names ("松山市道裁判所前南堀端町線") are long and not
        // signposted: the route-number shields and the main names say more
        if(c.kind == LabelKind::road_name && (std::strstr(c.str, "市道") != nullptr || std::strstr(c.str, "町道") != nullptr ||
                                              std::strstr(c.str, "村道") != nullptr)) {
            continue;
        }
        // the same text again nearby (a road split across tiles): skip
        auto dup = false;
        for(const auto& p : names) {
            if(p.name == c.name && std::fabs(p.x - c.x) < 160 && std::fabs(p.y - c.y) < 120) {
                dup = true;
                break;
            }
        }
        if(dup) {
            continue;
        }
        const auto st = label_style(c.kind, level);
        auto       tw = 0, th = 0;
        const auto skey  = uint64_t(st.font) << 32 | c.name;
        const auto it    = sizes.find(skey);
        const auto known = it != sizes.end();
        if(known) {
            tw = it->second.w;
            th = it->second.h;
        } else {
            estimate_text(st.font, c.str, tw, th);
        }
        if(tw <= 0) {
            continue;
        }
        const auto shield  = c.kind == LabelKind::road_ref;
        const auto station = c.kind == LabelKind::station;
        const auto padx    = shield ? 4.f : 1.f;
        const auto bw      = tw + padx * 2;
        const auto bh      = shield ? th * 0.85f + 2 : th * 0.85f;
        // text box: centred on the point; stations put the text above a dot
        const auto bx  = c.x - bw / 2;
        const auto by  = station ? c.y - 5 - bh : c.y - bh / 2;
        auto       box = Box{bx - 2, by - 1, bx + bw + 2, by + bh + 1};
        if(station) {
            box.y1 = c.y + 5;
        }
        if(box.x0 < clip_x0 || box.y0 < clip_y0 || box.x1 > clip_x1 || box.y1 > clip_y1) {
            continue;
        }
        // a label already on screen keeps its place until it overlaps by more
        // than this, so it doesn't blink at the edge of the route or another label
        const auto keep = c.sticky ? sticky_margin : 0.f;
        const auto tb   = Box{box.x0 + keep, box.y0 + keep, box.x1 - keep, box.y1 - keep};
        // never under the UI chrome (status strip, info band, enlarge panel)
        auto hit = false;
        for(const auto& m : mask) {
            if(!(tb.x1 < m.x || tb.x0 > m.x + m.w || tb.y1 < m.y || tb.y0 > m.y + m.h)) {
                hit = true;
                break;
            }
        }
        if(!hit && avoid.size() >= 2) {
            hit = box_hits_polyline(tb, avoid, avoid_hw);
        }
        for(const auto& p : placed) {
            if(hit) {
                break;
            }
            if(!(tb.x1 + label_gap < p.x0 || tb.x0 - label_gap > p.x1 || tb.y1 + label_gap < p.y0 || tb.y0 - label_gap > p.y1)) {
                hit = true;
            }
        }
        if(hit) {
            continue;
        }
        if(c.kind == LabelKind::suburb) {
            areas += 1;
        }
        // the box is reserved either way, so a label waiting for its budget
        // doesn't let lower-priority ones flicker into its place
        placed.push_back(box);
        names.push_back(PlacedName{c.name, c.x, c.y});
        cur_ids.push_back(c.id);
        count += 1;
        if(!known) {
            if(budget <= 0) {
                continue; // shaped in a later frame
            }
            budget -= 1;
            text->measure(st.font, c.str, &tw, &th); // rasterizes + uploads its glyphs now
            if(sizes.size() >= 65536) {
                sizes.clear(); // bound the memo
            }
            sizes.emplace(skey, TextSize{int16_t(tw), int16_t(th)});
            if(tw <= 0) {
                continue;
            }
        }
        const auto a = std::min(1.f, c.fade + label_dt / label_fade);
        queue.push_back(QueuedLabel{c.str, c.x, c.y, st.font, st.text, c.kind, c.sub, int16_t(tw), int16_t(th), a});
        cur_fades.push_back({c.id, a});
        c.shown = true;
    }
    // dropped this frame: keep drawing while it fades out
    for(const auto& c : cands) {
        if(c.shown || c.fade <= 0) {
            continue;
        }
        const auto a  = c.fade - label_dt / label_fade;
        const auto st = label_style(c.kind, level);
        const auto it = sizes.find(uint64_t(st.font) << 32 | c.name);
        if(a <= 0 || it == sizes.end()) {
            continue;
        }
        queue.push_back(QueuedLabel{c.str, c.x, c.y, st.font, st.text, c.kind, c.sub, it->second.w, it->second.h, a});
        cur_fades.push_back({c.id, a});
    }
    std::sort(cur_fades.begin(), cur_fades.end(), [](const LabelFade& a, const LabelFade& b) { return a.id < b.id; });
    fade.swap(cur_fades);
    stats.labels = int(queue.size());
    std::sort(cur_ids.begin(), cur_ids.end());
    prev.swap(cur_ids);
}

auto TileMap::render_labels(const Renderer& r) -> void {
    // A label is laid out on whole canvas pixels around its rounded anchor, then
    // the whole piece moves by the anchor's fraction: the text (subpx) and the
    // boxes (aa_rect) are both box-filtered, so they move smoothly with the map
    // and together (a label snapped to whole px shook against the roads; text
    // and box at separately rounded positions shifted against each other).
    for(const auto& q : queue) {
        r.set_alpha(q.alpha);
        const auto shield  = q.kind == LabelKind::road_ref;
        const auto station = q.kind == LabelKind::station;
        const auto padx    = shield ? 4.f : 1.f;
        const auto bw      = float(q.tw) + padx * 2;
        const auto bh      = std::round(shield ? q.th * 0.85f + 2 : q.th * 0.85f);
        const auto px      = std::round(q.x);
        const auto py      = std::round(q.y);
        const auto fx      = q.x - px;
        const auto fy      = q.y - py;
        const auto bx      = std::round(px - bw / 2) + fx;
        const auto by      = (station ? py - 5 - bh : std::round(py - bh / 2)) + fy;
        // text_y: TextCache draws from the top of the line box; glyphs sit a
        // bit low in Noto's line box, so centre on 0.85*height
        const auto ty = by + std::round(-q.th * 0.08f) + (shield ? 1.f : 0.f);
        const auto tx = bx + padx; // left edge of the text
        if(shield) {
            const auto bg = shield_col(q.sub);
            r.aa_rect(bx - 1, by - 1, bw + 2, bh + 2, mix(bg, Color{255, 255, 255}, 0.35f));
            r.aa_rect(bx, by, bw, bh, bg);
            text->draw(q.font, q.str, tx, ty, Align::left, q.col, true);
            continue;
        }
        if(station) {
            r.aa_rect(q.x - 4, q.y - 4, 8, 8, halo_col);
            r.aa_rect(q.x - 2.5f, q.y - 2.5f, 5, 5, q.col);
        }
        // 1px dark halo (8 directions) keeps text readable over roads
        static constexpr float off[8][2] = {{-1, 0}, {1, 0}, {0, -1}, {0, 1}, {-1, -1}, {1, -1}, {-1, 1}, {1, 1}};
        for(const auto& o : off) {
            text->draw(q.font, q.str, tx + o[0], ty + o[1], Align::left, halo_col, true);
        }
        text->draw(q.font, q.str, tx, ty, Align::left, q.col, true);
    }
    r.set_alpha(1);
}

auto TileMap::draw(const Renderer& r, const MapView& view, const int w, const int h) -> void {
    const auto t0 = ticks_ns();
    stats         = FrameStats();
    if(!reader.is_open()) {
        r.fill_rect(0, 0, float(w), float(h), land_col);
        return;
    }

    const auto  vt  = transform(view, w, h);
    const auto  lvl = reader.pick_level(view.zoom_mpp);
    const auto& L   = reader.level(lvl);
    stats.level     = int(lvl);

    // cull to the clip rect if one is set (the enlarge panel), else the canvas
    clip_x0 = 0;
    clip_y0 = 0;
    clip_x1 = float(w);
    clip_y1 = float(h);
    if(const auto& cr = r.clip_rect) {
        clip_x0 = float(cr->x);
        clip_y0 = float(cr->y);
        clip_x1 = float(cr->x + cr->w);
        clip_y1 = float(cr->y + cr->h);
    }

    // tiles intersecting the (rotated) view, with a margin for stroke width
    const auto margin = 16.f;
    const auto vr     = mapns::visible_rect(vt, w, h, margin);
    const auto S      = L.tile_size;
    const auto c0     = std::max<int64_t>(0, int64_t(std::floor((vr.minx - L.grid_x0) / S)));
    const auto c1     = std::min<int64_t>(int64_t(L.cols) - 1, int64_t(std::floor((vr.maxx - L.grid_x0) / S)));
    const auto r0     = std::max<int64_t>(0, int64_t(std::floor((vr.miny - L.grid_y0) / S)));
    const auto r1     = std::min<int64_t>(int64_t(L.rows) - 1, int64_t(std::floor((vr.maxy - L.grid_y0) / S)));
    const auto u      = S / nmap::tile_extent;
    const auto k      = u / vt.mpp;
    vis.clear();
    for(auto row = r0; row <= r1; row += 1) {
        for(auto col = c0; col <= c1; col += 1) {
            const auto tv = reader.tile(L, col, row);
            if(tv.empty()) {
                continue;
            }
            // only tiles whose rotated footprint touches the viewport
            const auto o  = vt.project(mapns::MercPt{L.grid_x0 + col * S, L.grid_y0 + row * S});
            auto       v  = VisTile{tv, o.x, o.y, float(vt.cos_h * k), float(-vt.sin_h * k), float(-vt.sin_h * k), float(-vt.cos_h * k)};
            const auto e  = float(nmap::tile_extent);
            const auto xs = std::array<float, 4>{v.ox, v.ox + e * v.xx, v.ox + e * v.yx, v.ox + e * (v.xx + v.yx)};
            const auto ys = std::array<float, 4>{v.oy, v.oy + e * v.xy, v.oy + e * v.yy, v.oy + e * (v.xy + v.yy)};
            if(*std::max_element(xs.begin(), xs.end()) < clip_x0 - margin || *std::min_element(xs.begin(), xs.end()) > clip_x1 + margin ||
               *std::max_element(ys.begin(), ys.end()) < clip_y0 - margin || *std::min_element(ys.begin(), ys.end()) > clip_y1 + margin) {
                continue;
            }
            vis.push_back(v);
        }
    }
    stats.tiles = int(vis.size());

    const auto with_labels = text != nullptr && labels_on;
    if(with_labels) {
        place_labels(int(lvl), view.zoom_mpp);
    }
    r.fill_rect(0, 0, float(w), float(h), land_col);

    // water
    const auto wc = water_col.fcolor();
    for(const auto& v : vis) {
        for(auto i = uint32_t(0); i < v.t.hdr->area_count; i += 1) {
            const auto& a = v.t.areas[i];
            if(a.kind != uint8_t(nmap::AreaKind::water)) {
                continue;
            }
            const auto* const p = v.t.pts + a.first;
            for(auto j = uint32_t(0); j + 2 < a.count; j += 3) {
                if(vbuf.size() + 3 > flush_verts) {
                    flush(r);
                }
                for(auto m = 0u; m < 3; m += 1) {
                    const auto q = p[j + m];
                    vbuf.push_back(Vertex{{v.ox + q.x * v.xx + q.y * v.yx, v.oy + q.x * v.xy + q.y * v.yy}, wc, {0, 0}});
                }
            }
        }
    }
    flush(r);

    for(auto pass = 0; pass < pass_count; pass += 1) {
        draw_lines_pass(r, pass, view.zoom_mpp);
    }

    if(with_labels) {
        render_labels(r);
    }
    stats.draw_ns = ticks_ns() - t0;
}

auto TileMap::nearest_label(const nmap::LabelKind kind, const LatLon p, const double radius_m) const -> std::string {
    if(!reader.is_open() || reader.level_count() == 0) {
        return {};
    }
    const auto& L    = reader.level(0);
    const auto  m    = mapns::to_merc(p);
    const auto  rad  = radius_m * mapns::merc_scale(p.lat); // mercator m
    const auto  S    = L.tile_size;
    const auto  u    = S / nmap::tile_extent;
    const auto  c0   = int64_t(std::floor((m.x - rad - L.grid_x0) / S));
    const auto  c1   = int64_t(std::floor((m.x + rad - L.grid_x0) / S));
    const auto  r0   = int64_t(std::floor((m.y - rad - L.grid_y0) / S));
    const auto  r1   = int64_t(std::floor((m.y + rad - L.grid_y0) / S));
    auto        best = rad * rad;
    auto        name = nmap::no_string;
    for(auto row = r0; row <= r1; row += 1) {
        for(auto col = c0; col <= c1; col += 1) {
            const auto tv = reader.tile(L, col, row);
            if(tv.empty()) {
                continue;
            }
            for(auto i = uint32_t(0); i < tv.hdr->label_count; i += 1) {
                const auto& l = tv.labels[i];
                if(l.kind != uint8_t(kind)) {
                    continue;
                }
                const auto dx = L.grid_x0 + col * S + l.x * u - m.x;
                const auto dy = L.grid_y0 + row * S + l.y * u - m.y;
                const auto d2 = dx * dx + dy * dy;
                if(d2 < best) {
                    best = d2;
                    name = l.name;
                }
            }
        }
    }
    return name == nmap::no_string ? std::string() : std::string(reader.str(name));
}
