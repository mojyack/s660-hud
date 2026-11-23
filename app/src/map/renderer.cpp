#include <algorithm>
#include <array>
#include <cmath>

#include "renderer.hpp"

// ---- map palette (always dark; distinct from the blue route color) ----
namespace {
using nmap::LineKind;
using nmap::RoadKind;

constexpr auto nkind = size_t(RoadKind::count);

auto fcol(const uint8_t r, const uint8_t g, const uint8_t b, const uint8_t a = 255) -> SDL_FColor {
    return SDL_FColor{r / 255.f, g / 255.f, b / 255.f, a / 255.f};
}

const auto col_sea   = fcol(6, 11, 22);     // background (sea)
const auto col_land  = fcol(17, 24, 40);    // land fill, a touch lighter than sea
const auto col_water = fcol(10, 30, 56);    // inland water / lakes
const auto col_casing = fcol(3, 6, 13);     // road outline

// per-kind fill colors (warm/neutral, brighter than the land)
const std::array<SDL_FColor, nkind> road_col = {
    fcol(255, 176, 74),  // motorway
    fcol(255, 156, 96),  // trunk
    fcol(240, 200, 120), // primary
    fcol(206, 212, 150), // secondary
    fcol(176, 190, 176), // tertiary
    fcol(150, 165, 188), // residential
    fcol(112, 128, 152), // service
};
// per-kind half widths in logical px (full width >= 3 px per §2-8)
const std::array<float, nkind> road_half = {3.2f, 2.9f, 2.7f, 2.4f, 2.1f, 1.9f, 1.6f};

// min ground m/px per kind would hide a road; used to thin out detail when zoomed
const std::array<float, nkind> road_maxmpp = {1e9f, 1e9f, 1e9f, 120.f, 70.f, 28.f, 16.f};
} // namespace

auto TileMap::open(const std::string& path) -> bool {
    return reader.open(path);
}

auto TileMap::flush(const Renderer& r) -> void {
    if(!ibuf.empty()) {
        SDL_RenderGeometry(r.sdl(), nullptr, vbuf.data(), int(vbuf.size()), ibuf.data(), int(ibuf.size()));
    }
    vbuf.clear();
    ibuf.clear();
}

auto TileMap::add_quad(const SDL_FPoint p[4], const SDL_FColor c) -> void {
    const auto base = int(vbuf.size());
    for(auto i = 0; i < 4; i += 1) {
        vbuf.push_back(SDL_Vertex{p[i], c, {0, 0}});
    }
    const int idx[6] = {base, base + 1, base + 2, base, base + 2, base + 3};
    ibuf.insert(ibuf.end(), idx, idx + 6);
}

auto TileMap::add_tri(const SDL_FPoint a, const SDL_FPoint b, const SDL_FPoint cc, const SDL_FColor c) -> void {
    const auto base = int(vbuf.size());
    vbuf.push_back(SDL_Vertex{a, c, {0, 0}});
    vbuf.push_back(SDL_Vertex{b, c, {0, 0}});
    vbuf.push_back(SDL_Vertex{cc, c, {0, 0}});
    ibuf.push_back(base);
    ibuf.push_back(base + 1);
    ibuf.push_back(base + 2);
}

auto TileMap::thick_seg(const SDL_FPoint& a, const SDL_FPoint& b, const float half, const SDL_FColor c) -> void {
    const auto dx = b.x - a.x;
    const auto dy = b.y - a.y;
    const auto l  = std::sqrt(dx * dx + dy * dy);
    if(l <= 0.0001f) {
        return;
    }
    const auto nx       = -dy / l * half;
    const auto ny       = dx / l * half;
    const SDL_FPoint p[4] = {{a.x + nx, a.y + ny}, {b.x + nx, b.y + ny}, {b.x - nx, b.y - ny}, {a.x - nx, a.y - ny}};
    add_quad(p, c);
}

auto TileMap::draw_areas(const Renderer& r, const nmap::ZoomHeader& z, const mapns::ViewTransform& t,
                         const mapns::MercRect& vis, const int kind, const SDL_FColor col) -> void {
    const auto  ox   = reader.header().origin_x;
    const auto  oy   = reader.header().origin_y;
    const auto* tris = reader.tris(z);
    const auto* ar   = reader.areas(z);
    for(auto i = uint32_t(0); i < z.area_count; i += 1) {
        const auto& a = ar[i];
        if(int(a.kind) != kind) {
            continue;
        }
        if(!vis.intersects(reader.merc_x(a.bbox.minx), reader.merc_y(a.bbox.miny),
                           reader.merc_x(a.bbox.maxx), reader.merc_y(a.bbox.maxy))) {
            continue;
        }
        for(auto k = uint32_t(0); k + 2 < a.tri_count; k += 3) {
            const auto& p0 = tris[a.tri_first + k];
            const auto& p1 = tris[a.tri_first + k + 1];
            const auto& p2 = tris[a.tri_first + k + 2];
            const auto s0  = t.project_i(p0.x, p0.y, ox, oy, nmap::kCoordUnit);
            const auto s1  = t.project_i(p1.x, p1.y, ox, oy, nmap::kCoordUnit);
            const auto s2  = t.project_i(p2.x, p2.y, ox, oy, nmap::kCoordUnit);
            add_tri(SDL_FPoint{s0.x, s0.y}, SDL_FPoint{s1.x, s1.y}, SDL_FPoint{s2.x, s2.y}, col);
            if(vbuf.size() > 60000) {
                flush(r);
            }
        }
    }
    flush(r);
}

auto TileMap::draw_roads(const Renderer& r, const nmap::ZoomHeader& z, const mapns::ViewTransform& t,
                         const mapns::MercRect& vis, const bool casing) -> void {
    const auto  ox  = reader.header().origin_x;
    const auto  oy  = reader.header().origin_y;
    const auto* pts = reader.points(z);
    const auto* rd  = reader.roads(z);
    const auto  mpp = t.mpp * std::cos(0.0); // ground mpp proxy handled by caller via zoom
    (void)mpp;
    // draw lower classes first so motorways end up on top
    for(auto kind_i = int(nkind) - 1; kind_i >= 0; kind_i -= 1) {
        const auto col  = casing ? col_casing : road_col[kind_i];
        const auto half = road_half[kind_i] + (casing ? 1.4f : 0.f);
        for(auto i = uint32_t(0); i < z.road_count; i += 1) {
            const auto& rr = rd[i];
            if(int(rr.kind) != kind_i) {
                continue;
            }
            if(!vis.intersects(reader.merc_x(rr.bbox.minx), reader.merc_y(rr.bbox.miny),
                               reader.merc_x(rr.bbox.maxx), reader.merc_y(rr.bbox.maxy))) {
                continue;
            }
            auto prev = t.project_i(pts[rr.pt_first].x, pts[rr.pt_first].y, ox, oy, nmap::kCoordUnit);
            for(auto k = uint32_t(1); k < rr.pt_count; k += 1) {
                const auto cur = t.project_i(pts[rr.pt_first + k].x, pts[rr.pt_first + k].y, ox, oy, nmap::kCoordUnit);
                thick_seg(SDL_FPoint{prev.x, prev.y}, SDL_FPoint{cur.x, cur.y}, half, col);
                // square join to fill the miter gap at interior vertices
                if(k + 1 < rr.pt_count) {
                    const SDL_FPoint jp[4] = {{cur.x - half, cur.y - half}, {cur.x + half, cur.y - half}, {cur.x + half, cur.y + half}, {cur.x - half, cur.y + half}};
                    add_quad(jp, col);
                }
                prev = cur;
            }
            if(vbuf.size() > 60000) {
                flush(r);
            }
        }
        flush(r);
    }
}

auto TileMap::draw_lines(const Renderer& r, const nmap::ZoomHeader& z, const mapns::ViewTransform& t,
                         const mapns::MercRect& vis) -> void {
    const auto  ox  = reader.header().origin_x;
    const auto  oy  = reader.header().origin_y;
    const auto* pts = reader.points(z);
    const auto* ln  = reader.lines(z);
    for(auto i = uint32_t(0); i < z.line_count; i += 1) {
        const auto& ll = ln[i];
        if(!vis.intersects(reader.merc_x(ll.bbox.minx), reader.merc_y(ll.bbox.miny),
                           reader.merc_x(ll.bbox.maxx), reader.merc_y(ll.bbox.maxy))) {
            continue;
        }
        const auto col  = ll.kind == uint8_t(LineKind::rail) ? fcol(96, 108, 132) : col_water;
        const auto half = ll.kind == uint8_t(LineKind::rail) ? 1.3f : 1.6f;
        auto       prev = t.project_i(pts[ll.pt_first].x, pts[ll.pt_first].y, ox, oy, nmap::kCoordUnit);
        for(auto k = uint32_t(1); k < ll.pt_count; k += 1) {
            const auto cur = t.project_i(pts[ll.pt_first + k].x, pts[ll.pt_first + k].y, ox, oy, nmap::kCoordUnit);
            thick_seg(SDL_FPoint{prev.x, prev.y}, SDL_FPoint{cur.x, cur.y}, half, col);
            prev = cur;
        }
        if(vbuf.size() > 60000) {
            flush(r);
        }
    }
    flush(r);
}

auto TileMap::draw_labels(const Renderer& r, const nmap::ZoomHeader& z, const mapns::ViewTransform& t,
                          const mapns::MercRect& vis, const int w, const int h) -> void {
    if(text == nullptr) {
        return;
    }
    placed.clear();
    const auto  ox = reader.header().origin_x;
    const auto  oy = reader.header().origin_y;
    const auto* lb = reader.labels(z);
    // labels are stored roughly in input order; draw by importance (rank asc)
    auto order = std::vector<uint32_t>(z.label_count);
    for(auto i = uint32_t(0); i < z.label_count; i += 1) {
        order[i] = i;
    }
    std::sort(order.begin(), order.end(), [&](const uint32_t a, const uint32_t b) { return lb[a].rank < lb[b].rank; });

    for(const auto i : order) {
        const auto& la = lb[i];
        const auto  mx = reader.merc_x(la.x);
        const auto  my = reader.merc_y(la.y);
        if(!vis.intersects(mx, my, mx, my)) {
            continue;
        }
        const auto sp = t.project_i(la.x, la.y, ox, oy, nmap::kCoordUnit);
        if(sp.x < -40 || sp.x > w + 40 || sp.y < -20 || sp.y > h + 20) {
            continue;
        }
        const auto* name = reader.str(la.name_ref);
        if(name[0] == 0) {
            continue;
        }
        const auto size = la.rank <= 1 ? FontSize::sm : FontSize::xs;
        auto       tw   = 0;
        auto       th   = 0;
        text->measure(size, name, &tw, &th);
        if(tw == 0) {
            continue;
        }
        const auto cx   = sp.x;
        const auto top  = sp.y - th - 3.f; // place above the point
        const auto minx = cx - tw / 2.f - 2;
        const auto maxx = cx + tw / 2.f + 2;
        const auto miny = top - 1;
        const auto maxy = top + th + 1;
        auto       hit  = false;
        for(const auto& p : placed) {
            if(!(maxx < p.minx || minx > p.maxx || maxy < p.miny || miny > p.maxy)) {
                hit = true;
                break;
            }
        }
        if(hit) {
            continue;
        }
        placed.push_back(PlacedLabel{minx, miny, maxx, maxy});
        // dark pill behind the text for contrast on the map
        r.fill_rect(minx, miny, maxx - minx, maxy - miny, Color{6, 10, 20, 200});
        // station marker dot
        const auto tc = la.kind == uint8_t(nmap::LabelKind::station) ? Color{120, 200, 255} : Color{236, 242, 250};
        text->draw(size, name, cx, top, Align::center, tc);
    }
}

auto TileMap::draw(const Renderer& r, const MapView& view, const int w, const int h) -> void {
    // background = sea everywhere; land polygons paint over it
    r.fill_rect(0, 0, float(w), float(h), Color{col_sea.r * 255, col_sea.g * 255, col_sea.b * 255, 255});
    if(!reader.is_open()) {
        return;
    }

    const auto anchor_y = view.north_up ? h * 0.5f : h * 0.62f;
    const auto t        = mapns::ViewTransform::make(view.center, view.zoom_mpp, view.heading_deg,
                                                     view.north_up, w * 0.5f, anchor_y);
    const auto vis      = mapns::visible_rect(t, float(w), float(h), 48.f);
    const auto zi       = reader.pick_zoom(view.zoom_mpp);
    const auto& z       = reader.zoom(zi);

    SDL_SetRenderDrawBlendMode(r.sdl(), SDL_BLENDMODE_BLEND);

    draw_areas(r, z, t, vis, int(nmap::AreaKind::land), col_land);
    draw_areas(r, z, t, vis, int(nmap::AreaKind::water), col_water);
    draw_lines(r, z, t, vis);
    draw_roads(r, z, t, vis, true);  // casing
    draw_roads(r, z, t, vis, false); // fill
    draw_labels(r, z, t, vis, w, h);
}
