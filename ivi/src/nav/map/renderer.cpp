#include "renderer.hpp"
#include "../../core/time.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <span>
#include <string>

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

// A line is drawn in one or more roles (the old draw passes); each role
// is a layer (depth) and a width / colour per road kind
enum Role : uint8_t {
    role_river,
    role_tunnel,
    role_rail,
    role_casing,
    role_fill,
    role_bcasing, // bridges layered over the roads they cross (below bridge_mpp)
    role_bfill,
    role_casing_bl, // the same bridges as ordinary roads (above bridge_mpp)
    role_fill_bl,
    role_count,
};

// draw order: higher layers are drawn over lower ones (z = 1 + layer * 16 + kind; 0 = water)
constexpr auto role_layer = std::array<uint8_t, role_count>{0, 1, 2, 3, 4, 5, 6, 3, 4};

// width index of a role / kind / link: 4 per vec4 of the shader's u_st
constexpr auto style_of(const int role, const int kind, const bool link) -> int {
    return role * 18 + kind * 2 + (link ? 1 : 0);
}
constexpr auto style_water = style_of(role_count, 0, false); // width 0: the corner stays put
constexpr auto style_vec4s = (style_water + 4) / 4;

auto is_bridge(const nmap::LineRec& l) -> bool {
    return (l.flags & nmap::line_bridge) != 0 || l.layer > 8;
}

auto is_tunnel(const nmap::LineRec& l) -> bool {
    return (l.flags & nmap::line_tunnel) != 0 || l.layer < 8;
}

// the roles line `l` is drawn in (returns the count)
auto line_roles(const nmap::LineRec& l, std::array<Role, 4>& out) -> int {
    const auto kind = LineKind(l.kind);
    if(kind == LineKind::river) {
        out[0] = role_river;
        return 1;
    }
    if(is_tunnel(l)) {
        out[0] = role_tunnel;
        return 1;
    }
    if(kind == LineKind::rail) {
        out[0] = role_rail;
        return 1;
    }
    if(is_bridge(l)) {
        out = {role_casing_bl, role_fill_bl, role_bcasing, role_bfill};
        return 4;
    }
    out[0] = role_casing;
    out[1] = role_fill;
    return 2;
}

auto role_color(const Role role, const LineKind kind) -> Color {
    switch(role) {
    case role_river:
        return water_col;
    case role_rail:
        return rail_col;
    case role_tunnel:
        return kind == LineKind::rail ? mix(rail_col, land_col, 0.55f) : mix(road_styles[size_t(kind)].fill, land_col, 0.6f);
    case role_casing:
    case role_bcasing:
    case role_casing_bl:
        return road_styles[size_t(kind)].casing;
    default:
        return road_styles[size_t(kind)].fill;
    }
}

// full width (px) of a role / kind at this scale; 0 = not drawn
auto role_width(const Role role, const LineKind kind, const bool link, const double mpp) -> float {
    const auto flags = link ? uint8_t(nmap::line_link) : uint8_t(0);
    switch(role) {
    case role_river:
        return std::clamp(float(12.0 / mpp), 2.0f, 5.0f);
    case role_rail:
        return mpp < 6 ? 3.0f : 2.0f;
    case role_tunnel:
        return kind == LineKind::rail ? 2.0f : kind >= LineKind::service ? road_width(kind, flags, mpp)
                                                                         : 0.f;
    default:
        break;
    }
    if(kind < LineKind::service) {
        return 0;
    }
    // service roads (parking aisles, driveways) only in the detailed view
    if(kind == LineKind::service && mpp > service_max_mpp) {
        return 0;
    }
    const auto layered = mpp < bridge_mpp;
    if((role == role_bcasing || role == role_bfill) && !layered) {
        return 0;
    }
    if((role == role_casing_bl || role == role_fill_bl) && layered) {
        return 0;
    }
    const auto w = road_width(kind, flags, mpp);
    if(role == role_casing || role == role_bcasing || role == role_casing_bl) {
        return mpp > overview_mpp ? 0 : casing_width(w);
    }
    return w;
}

// Segments are drawn as quads extended by the half width at both ends; the
// fragment shader cuts the ends round (capsules), which also gives the round
// joins. Widths come from u_st every frame, so a mesh fits every scale.
constexpr auto mesh_vs = R"(
attribute vec4 a_ab;
attribute vec4 a_col;
attribute vec4 a_info; // end, side, style, caps
uniform vec4 u_xf;     // canvas px -> ndc
uniform vec4 u_tx;     // screen px per tile unit: x (xx, xy), y (yx, yy)
uniform vec2 u_to;     // screen px of the tile origin
uniform vec4 u_st[STYLE_VEC4S]; // half widths, 4 styles per vec4
varying vec4 v_seg;    // along, across (px), segment length, half width
varying vec3 v_col;
void main() {
    vec2  a    = u_to + a_ab.x * u_tx.xy + a_ab.y * u_tx.zw;
    vec2  b    = u_to + a_ab.z * u_tx.xy + a_ab.w * u_tx.zw;
    float s    = a_info.z;
    float q    = floor(s / 4.0 + 0.1);
    float h    = dot(u_st[int(q)], vec4(equal(vec4(s - q * 4.0), vec4(0.0, 1.0, 2.0, 3.0))));
    vec2  d    = b - a;
    float len  = length(d);
    vec2  u    = len > 1e-4 ? d / len : vec2(1.0, 0.0);
    float bs   = mod(a_info.w, 2.0);
    float be   = floor(a_info.w / 2.0 + 0.1);
    float side = (a_info.y * 2.0 - 1.0) * h;
    float t    = a_info.x > 0.5 ? len + h * (1.0 - be) : -h * (1.0 - bs);
    vec2  p    = a + u * t + vec2(-u.y, u.x) * side;
    v_seg      = vec4(t, side, len, h);
    v_col      = a_col.rgb;
    gl_Position = vec4(p * u_xf.xy + u_xf.zw, 1.0 - (a_col.a * 255.0 + 1.0) / 128.0, 1.0);
}
)";

constexpr auto mesh_fs = R"(
#ifdef GL_FRAGMENT_PRECISION_HIGH
precision highp float;
#else
precision mediump float;
#endif
uniform float u_alpha;
varying vec4 v_seg;
varying vec3 v_col;
void main() {
    float dx = max(0.0, max(-v_seg.x, v_seg.x - v_seg.z));
    if(dx * dx + v_seg.y * v_seg.y > v_seg.w * v_seg.w) {
        discard;
    }
    gl_FragColor = vec4(v_col, u_alpha);
}
)";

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

constexpr auto mesh_budget     = size_t(16) << 20;  // bytes of tile meshes kept (GPU buffers are CMA)
constexpr auto max_meshes      = size_t(96);        // tiles kept (their cell lists stay in memory)
constexpr auto build_budget_ns = uint64_t(3000000); // cell building per draw while a new level is pending
constexpr auto max_labels      = 22;
constexpr auto max_areas       = 5;   // quarter / suburb names per view (they fill every block otherwise)
constexpr auto label_gap       = 5.f; // extra free space around each label box
constexpr auto sticky_margin   = 3.f; // a label shown last frame may overlap this much before it is dropped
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

auto TileMap::init_gl() -> bool {
    const auto vs = std::string("#define STYLE_VEC4S ") + std::to_string(style_vec4s) + "\n" + mesh_vs;
    prog          = Renderer::make_program(vs.c_str(), mesh_fs, {"a_ab", "a_col", "a_info"});
    if(prog == 0) {
        return false;
    }
    glUseProgram(prog);
    glUniform4f(glGetUniformLocation(prog, "u_xf"), 2.f / canvas_w, -2.f / canvas_h, -1.f, 1.f);
    u_tx    = glGetUniformLocation(prog, "u_tx");
    u_to    = glGetUniformLocation(prog, "u_to");
    u_st    = glGetUniformLocation(prog, "u_st");
    u_alpha = glGetUniformLocation(prog, "u_alpha");
    // index buffers shared by every chunk (vertices start at the chunk's own offset)
    auto idx = std::vector<uint16_t>();
    for(auto q = 0; q < block_verts / 4; q += 1) {
        const auto b = uint16_t(q * 4);
        idx.insert(idx.end(), {b, uint16_t(b + 1), uint16_t(b + 2), b, uint16_t(b + 2), uint16_t(b + 3)});
    }
    glGenBuffers(1, &quad_ibo);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, quad_ibo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, GLsizeiptr(idx.size() * 2), idx.data(), GL_STATIC_DRAW);
    idx.clear();
    for(auto i = 0; i < block_verts; i += 1) {
        idx.push_back(uint16_t(i));
    }
    glGenBuffers(1, &tri_ibo);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, tri_ibo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, GLsizeiptr(idx.size() * 2), idx.data(), GL_STATIC_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    return true;
}

// a tile's mesh, its primitives sorted into cells (nothing built yet)
auto TileMap::mesh(const VisTile& v) -> TileMesh& {
    auto& m = meshes[v.key];
    m.used  = draw_no;
    if(!m.cells.empty()) {
        return m;
    }
    const auto nc = v.cells * v.cells;
    m.cells.resize(size_t(nc));
    for(auto& c : m.cells) {
        c.box = Box{1e9f, 1e9f, -1e9f, -1e9f};
    }
    const auto cell_of = [&](const int x, const int y) {
        const auto cx = std::clamp(x * v.cells / nmap::tile_extent, 0, v.cells - 1);
        const auto cy = std::clamp(y * v.cells / nmap::tile_extent, 0, v.cells - 1);
        return cy * v.cells + cx;
    };
    const auto grow = [](Box& b, const nmap::Pt16 p) {
        b.x0 = std::min(b.x0, float(p.x));
        b.y0 = std::min(b.y0, float(p.y));
        b.x1 = std::max(b.x1, float(p.x));
        b.y1 = std::max(b.y1, float(p.y));
    };
    m.refs.clear();
    ref_cell.clear();
    for(auto i = uint32_t(0); i < v.t.hdr->area_count; i += 1) {
        const auto& a = v.t.areas[i];
        if(a.kind != uint8_t(nmap::AreaKind::water)) {
            continue;
        }
        const auto* const p = v.t.pts + a.first;
        for(auto j = uint32_t(0); j + 2 < a.count; j += 3) {
            const auto c = cell_of((p[j].x + p[j + 1].x + p[j + 2].x) / 3, (p[j].y + p[j + 1].y + p[j + 2].y) / 3);
            for(auto k = 0u; k < 3; k += 1) {
                grow(m.cells[size_t(c)].box, p[j + k]);
            }
            m.refs.push_back(MeshRef{i | tri_bit, j});
            ref_cell.push_back(c);
        }
    }
    for(auto i = uint32_t(0); i < v.t.hdr->line_count; i += 1) {
        const auto& l = v.t.lines[i];
        const auto* p = v.t.pts + l.first;
        for(auto j = uint32_t(0); j + 1 < l.count; j += 1) {
            if(p[j].x == p[j + 1].x && p[j].y == p[j + 1].y) {
                continue;
            }
            const auto c = cell_of((p[j].x + p[j + 1].x) / 2, (p[j].y + p[j + 1].y) / 2);
            grow(m.cells[size_t(c)].box, p[j]);
            grow(m.cells[size_t(c)].box, p[j + 1]);
            m.refs.push_back(MeshRef{i, j});
            ref_cell.push_back(c);
        }
    }
    // counting sort by cell (stable: water first, then lines in the file's order)
    for(const auto c : ref_cell) {
        m.cells[size_t(c)].count += 1;
    }
    auto first = 0;
    for(auto& c : m.cells) {
        c.first = first;
        first += c.count;
        c.count = 0;
    }
    auto sorted = std::vector<MeshRef>(m.refs.size());
    for(auto i = size_t(0); i < m.refs.size(); i += 1) {
        auto& c                           = m.cells[size_t(ref_cell[i])];
        sorted[size_t(c.first + c.count)] = m.refs[i];
        c.count += 1;
    }
    m.refs.swap(sorted);
    return m;
}

auto TileMap::cell_visible(const VisTile& v, const Box& b) const -> bool {
    // bounds grow by this on screen: half the widest casing, plus the round ends
    constexpr auto margin = 12.f;
    if(b.x0 > b.x1) {
        return false; // empty
    }
    const auto xs = std::array<float, 4>{v.ox + b.x0 * v.xx + b.y0 * v.yx, v.ox + b.x1 * v.xx + b.y0 * v.yx, v.ox + b.x0 * v.xx + b.y1 * v.yx,
                                         v.ox + b.x1 * v.xx + b.y1 * v.yx};
    const auto ys = std::array<float, 4>{v.oy + b.x0 * v.xy + b.y0 * v.yy, v.oy + b.x1 * v.xy + b.y0 * v.yy, v.oy + b.x0 * v.xy + b.y1 * v.yy,
                                         v.oy + b.x1 * v.xy + b.y1 * v.yy};
    return !(*std::max_element(xs.begin(), xs.end()) < clip_x0 - margin || *std::min_element(xs.begin(), xs.end()) > clip_x1 + margin ||
             *std::max_element(ys.begin(), ys.end()) < clip_y0 - margin || *std::min_element(ys.begin(), ys.end()) > clip_y1 + margin);
}

auto TileMap::build_cell(const VisTile& v, TileMesh& m, MeshCell& c) -> void {
    c.built = true;
    // generate: water triangles, then segment quads (one per role)
    mverts.clear();
    auto       tri_verts = size_t(0);
    auto       roles     = std::array<Role, 4>();
    const auto refs      = std::span(m.refs).subspan(size_t(c.first), size_t(c.count));
    for(const auto& ref : refs) {
        if(ref.rec & tri_bit) {
            const auto* const p = v.t.pts + v.t.areas[ref.rec & ~tri_bit].first + ref.pt;
            for(auto k = 0; k < 3; k += 1) {
                mverts.push_back(MeshVert{p[k].x, p[k].y, p[k].x, p[k].y, water_col.r, water_col.g, water_col.b, 0, 0, 0, uint8_t(style_water), 0});
            }
            tri_verts += 3;
            continue;
        }
        const auto& l    = v.t.lines[ref.rec];
        const auto  a    = v.t.pts[l.first + ref.pt];
        const auto  b    = v.t.pts[l.first + ref.pt + 1];
        const auto  link = (l.flags & nmap::line_link) != 0;
        const auto  nr   = line_roles(l, roles);
        for(auto r = 0; r < nr; r += 1) {
            const auto role  = roles[size_t(r)];
            const auto col   = role_color(role, LineKind(l.kind));
            const auto z     = uint8_t(1 + role_layer[role] * 16 + l.kind);
            const auto style = uint8_t(style_of(role, l.kind, link));
            // bridge casings get butt ends so they don't notch the ground road they connect to
            const auto caps = role == role_bcasing ? uint8_t((ref.pt == 0 ? 1 : 0) | (ref.pt + 2 == l.count ? 2 : 0)) : uint8_t(0);
            for(const auto [end, side] : {std::pair{0, 0}, {1, 0}, {1, 1}, {0, 1}}) {
                mverts.push_back(MeshVert{a.x, a.y, b.x, b.y, col.r, col.g, col.b, z, uint8_t(end), uint8_t(side), style, caps});
            }
        }
    }
    // store into the tile's blocks; a chunk never spans two blocks
    auto pos = size_t(0);
    while(pos < mverts.size()) {
        const auto tris = pos < tri_verts;
        const auto n    = tris ? 3 : 4;
        if(m.block_used + n > block_verts) {
            if(free_blocks.empty()) {
                auto vbo = GLuint(0);
                glGenBuffers(1, &vbo);
                glBindBuffer(GL_ARRAY_BUFFER, vbo);
                glBufferData(GL_ARRAY_BUFFER, block_verts * sizeof(MeshVert), nullptr, GL_STATIC_DRAW);
                free_blocks.push_back(uint16_t(blocks.size()));
                blocks.push_back(vbo);
            }
            m.blocks.push_back(free_blocks.back());
            free_blocks.pop_back();
            m.block_used = 0;
        }
        const auto end   = tris ? tri_verts : mverts.size();
        const auto prims = std::min((end - pos) / size_t(n), size_t((block_verts - m.block_used) / n));
        const auto chunk = MeshChunk{m.blocks.back(), uint16_t(m.block_used), uint16_t(prims), tris};
        glBindBuffer(GL_ARRAY_BUFFER, blocks[chunk.block]);
        glBufferSubData(GL_ARRAY_BUFFER, GLintptr(m.block_used * sizeof(MeshVert)), GLsizeiptr(prims * n * sizeof(MeshVert)), &mverts[pos]);
        c.chunks.push_back(chunk);
        m.block_used += int(prims) * n;
        pos += prims * size_t(n);
    }
}

// build the visible cells not built yet, while within the budget (0: all);
// true if every visible cell is built
auto TileMap::prepare(const uint64_t budget_ns) -> bool {
    const auto t0 = ticks_ns();
    for(const auto& v : vis) {
        auto& m = mesh(v);
        for(auto& c : m.cells) {
            if(c.built || !cell_visible(v, c.box)) {
                continue;
            }
            if(budget_ns > 0 && ticks_ns() - t0 > budget_ns) {
                return false;
            }
            build_cell(v, m, c);
        }
    }
    return true;
}

// drop the least recently drawn tiles while over the budget, keeping their blocks for reuse
auto TileMap::evict() -> void {
    while((blocks.size() - free_blocks.size()) * block_verts * sizeof(MeshVert) > mesh_budget || meshes.size() > max_meshes) {
        auto lru = meshes.end();
        for(auto it = meshes.begin(); it != meshes.end(); ++it) {
            // not drawn this frame (the main map and the panel: 2 draws a frame)
            if(it->second.used + 2 < draw_no && (lru == meshes.end() || it->second.used < lru->second.used)) {
                lru = it;
            }
        }
        if(lru == meshes.end()) {
            return;
        }
        free_blocks.insert(free_blocks.end(), lru->second.blocks.begin(), lru->second.blocks.end());
        meshes.erase(lru);
    }
}

auto TileMap::draw_meshes(const Renderer& r, const double mpp) -> void {
    auto st = std::array<float, style_vec4s * 4>();
    for(auto role = 0; role < role_count; role += 1) {
        for(auto k = 0; k < int(LineKind::count); k += 1) {
            for(const auto link : {false, true}) {
                st[size_t(style_of(role, k, link))] = role_width(Role(role), LineKind(k), link, mpp) / 2;
            }
        }
    }
    glUseProgram(prog);
    glUniform4fv(u_st, style_vec4s, st.data());
    glUniform1f(u_alpha, r.alpha);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glClear(GL_DEPTH_BUFFER_BIT); // inside the clip rect only (scissor)
    auto ibo = GLuint(0);
    for(const auto& v : vis) {
        const auto& m = meshes[v.key];
        stats.lines += int(v.t.hdr->line_count);
        glUniform2f(u_to, v.ox, v.oy);
        glUniform4f(u_tx, v.xx, v.xy, v.yx, v.yy);
        for(const auto& c : m.cells) {
            if(!c.built || !cell_visible(v, c.box)) {
                continue;
            }
            for(const auto& ch : c.chunks) {
                constexpr auto stride = GLsizei(sizeof(MeshVert));
                const auto     base   = size_t(ch.vfirst) * sizeof(MeshVert);
                const auto     want   = ch.tris ? tri_ibo : quad_ibo;
                if(ibo != want) {
                    ibo = want;
                    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ibo);
                }
                glBindBuffer(GL_ARRAY_BUFFER, blocks[ch.block]);
                glVertexAttribPointer(0, 4, GL_SHORT, GL_FALSE, stride, reinterpret_cast<const void*>(base + offsetof(MeshVert, ax)));
                glVertexAttribPointer(1, 4, GL_UNSIGNED_BYTE, GL_TRUE, stride, reinterpret_cast<const void*>(base + offsetof(MeshVert, r)));
                glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_FALSE, stride, reinterpret_cast<const void*>(base + offsetof(MeshVert, end)));
                glDrawElements(GL_TRIANGLES, ch.prims * (ch.tris ? 3 : 6), GL_UNSIGNED_SHORT, nullptr);
                stats.verts += uint64_t(ch.prims) * (ch.tris ? 3 : 4);
            }
        }
    }
    // back to the app's renderer (client-side arrays)
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    glDisable(GL_DEPTH_TEST);
    glUseProgram(r.program);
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
static auto estimate_text(const float em, const char* s, int& w, int& h) -> void {
    auto ems = 0.f;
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
            estimate_text(float(text->px(st.font)), c.str, tw, th);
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
            tw = text->width(st.font, c.str); // rasterizes + uploads its glyphs now
            th = text->height(st.font);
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

auto TileMap::collect_tiles(const mapns::ViewTransform& vt, const uint32_t lvl, const int w, const int h) -> void {
    const auto& L = reader.level(lvl);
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
    // cells of about 100 px at the level's coarse end (ground ~120 m per 100 px; mercator > ground)
    const auto coarse = L.max_mpp < 1e8f ? double(L.max_mpp) : 4.0 * L.min_mpp;
    const auto cells  = int(std::clamp(std::lround(S / (coarse * 120)), 1l, 8l));
    vis.clear();
    for(auto row = r0; row <= r1; row += 1) {
        for(auto col = c0; col <= c1; col += 1) {
            const auto tv = reader.tile(L, col, row);
            if(tv.empty()) {
                continue;
            }
            // only tiles whose rotated footprint touches the viewport
            const auto o   = vt.project(mapns::MercPt{L.grid_x0 + col * S, L.grid_y0 + row * S});
            const auto key = uint64_t(lvl) << 56 | uint64_t(row) << 28 | uint64_t(col);
            auto       v   = VisTile{tv, key, cells, o.x, o.y, float(vt.cos_h * k), float(-vt.sin_h * k), float(-vt.sin_h * k), float(-vt.cos_h * k)};
            const auto e   = float(nmap::tile_extent);
            const auto xs  = std::array<float, 4>{v.ox, v.ox + e * v.xx, v.ox + e * v.yx, v.ox + e * (v.xx + v.yx)};
            const auto ys  = std::array<float, 4>{v.oy, v.oy + e * v.xy, v.oy + e * v.yy, v.oy + e * (v.xy + v.yy)};
            if(*std::max_element(xs.begin(), xs.end()) < clip_x0 - margin || *std::min_element(xs.begin(), xs.end()) > clip_x1 + margin ||
               *std::max_element(ys.begin(), ys.end()) < clip_y0 - margin || *std::min_element(ys.begin(), ys.end()) > clip_y1 + margin) {
                continue;
            }
            vis.push_back(v);
        }
    }
}

auto TileMap::draw(const Renderer& r, const MapView& view, const int w, const int h) -> void {
    const auto t0 = ticks_ns();
    stats         = FrameStats();
    draw_no += 1;
    if(!reader.is_open() || (prog == 0 && !init_gl())) {
        r.fill_rect(0, 0, float(w), float(h), land_col);
        return;
    }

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

    // A new level's cells are built over a few frames (a whole view of
    // level 1 is ~50k vertices, ~30 ms on the Zero 2W); until they are all
    // there the level drawn before stays (its new cells, a few at the
    // edge, are built at once).
    const auto vt    = transform(view, w, h);
    auto       lvl   = reader.pick_level(view.zoom_mpp);
    auto&      shown = shown_level[size_t(slot)];
    if(slot_draw[size_t(slot)] + 2 < draw_no) {
        shown = -1; // not drawn in the last frame (the panel opening): nothing to keep
    }
    slot_draw[size_t(slot)] = draw_no;
    evict();
    collect_tiles(vt, lvl, w, h);
    if(!prepare(shown >= 0 && uint32_t(shown) != lvl ? build_budget_ns : 0)) {
        lvl = uint32_t(shown);
        collect_tiles(vt, lvl, w, h);
        prepare(0);
    }
    shown       = int(lvl);
    stats.level = int(lvl);
    stats.tiles = int(vis.size());

    const auto with_labels = text != nullptr && labels_on;
    if(with_labels) {
        place_labels(int(lvl), view.zoom_mpp);
    }
    r.fill_rect(0, 0, float(w), float(h), land_col);

    draw_meshes(r, view.zoom_mpp);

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
