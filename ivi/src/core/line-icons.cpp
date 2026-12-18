#include "line-icons.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

namespace {
// an icon: strokes (open / closed polylines) and filled polygons, in a unit
// box -1..1 (y down)
struct Part {
    std::vector<FPoint> pts;
    bool                fill  = false; // a filled polygon, else a stroke
    float               width = 1;     // stroke width, times the base width
};
using Shape = std::vector<Part>;

auto stroke(std::vector<FPoint> pts, const float width = 1) -> Part {
    return {std::move(pts), false, width};
}

auto fill(std::vector<FPoint> pts) -> Part {
    return {std::move(pts), true, 1};
}

auto arc(const FPoint c, const float r, const float a0, const float a1, const int n = 40) -> std::vector<FPoint> {
    auto v = std::vector<FPoint>();
    for(auto i = 0; i <= n; i += 1) {
        const auto a = a0 + (a1 - a0) * float(i) / float(n);
        v.push_back({c.x + r * std::cos(a), c.y + r * std::sin(a)});
    }
    return v;
}

auto circle(const float r = .88f) -> Part {
    return stroke(arc({0, 0}, r, 0, 2 * pi_f, 48));
}

auto disc(const FPoint c, const float r) -> Part {
    auto v = arc(c, r, 0, 2 * pi_f, 24);
    v.pop_back();
    return fill(std::move(v));
}

// a filled ellipse (radii rx, ry) turned by a radians: a note head
auto ellipse(const FPoint c, const float rx, const float ry, const float a) -> Part {
    auto v = std::vector<FPoint>();
    for(auto i = 0; i < 32; i += 1) {
        const auto t = 2 * pi_f * float(i) / 32;
        const auto x = rx * std::cos(t), y = ry * std::sin(t);
        v.push_back({c.x + x * std::cos(a) - y * std::sin(a), c.y + x * std::sin(a) + y * std::cos(a)});
    }
    return fill(std::move(v));
}

// a cubic bezier from a to d (controls b, c)
auto bezier(const FPoint a, const FPoint b, const FPoint c, const FPoint d, const int n = 16) -> std::vector<FPoint> {
    auto v = std::vector<FPoint>();
    for(auto i = 0; i <= n; i += 1) {
        const auto t = float(i) / float(n), u = 1 - t;
        const auto k0 = u * u * u, k1 = 3 * u * u * t, k2 = 3 * u * t * t, k3 = t * t * t;
        v.push_back({k0 * a.x + k1 * b.x + k2 * c.x + k3 * d.x, k0 * a.y + k1 * b.y + k2 * c.y + k3 * d.y});
    }
    return v;
}

// the navigation arrow, scaled by k
auto nav_arrow(const float k) -> Part {
    return fill({{0, -.85f * k}, {.65f * k, .75f * k}, {0, .38f * k}, {-.65f * k, .75f * k}});
}

auto shape(const LineIcon icon) -> Shape {
    switch(icon) {
    case LineIcon::check:
        return {circle(), stroke({{-.4f, .02f}, {-.12f, .3f}, {.42f, -.28f}})};
    case LineIcon::pause:
        return {stroke({{-.3f, -.55f}, {-.3f, .55f}}, 2.2f), stroke({{.3f, -.55f}, {.3f, .55f}}, 2.2f)};
    case LineIcon::play: {
        const auto t = std::vector<FPoint>{{-.45f, -.62f}, {.68f, 0}, {-.45f, .62f}};
        auto       o = t;
        o.push_back(t.front());
        return {fill(t), stroke(o)};
    }
    case LineIcon::xmark:
        return {circle(), stroke({{-.32f, -.32f}, {.32f, .32f}}), stroke({{-.32f, .32f}, {.32f, -.32f}})};
    case LineIcon::location:
        return {nav_arrow(1)};
    case LineIcon::alert:
        return {stroke({{0, -.82f}, {.92f, .76f}, {-.92f, .76f}, {0, -.82f}}), stroke({{0, -.25f}, {0, .22f}}), disc({0, .5f}, .09f)};
    case LineIcon::note: // a tilted oval head and a curved flag
        return {ellipse({-.23f, .61f}, .36f, .26f, -22 * pi_f / 180), stroke({{.07f, .52f}, {.07f, -.8f}}),
                stroke(bezier({.07f, -.8f}, {.11f, -.44f}, {.59f, -.39f}, {.47f, .06f}))};
    case LineIcon::heading_up:
        return {circle(.92f), nav_arrow(.68f)};
    case LineIcon::north_up:
        return {circle(.92f), stroke({{-.36f, .48f}, {-.36f, -.48f}, {.36f, .48f}, {.36f, -.48f}}, 1.1f)};
    case LineIcon::toll: // ¥
        return {stroke({{-.55f, -.8f}, {0, -.1f}, {.55f, -.8f}}, 1.2f), stroke({{0, -.1f}, {0, .85f}}, 1.2f),
                stroke({{-.45f, .05f}, {.45f, .05f}}, 1.2f), stroke({{-.45f, .4f}, {.45f, .4f}}, 1.2f)};
    case LineIcon::winding: {
        auto v = std::vector<FPoint>();
        for(auto i = 0; i <= 16; i += 1) {
            const auto y = -.85f + 1.7f * float(i) / 16;
            v.push_back({.42f * std::sin(y * pi_f * 1.1f), y});
        }
        return {stroke(v)};
    }
    case LineIcon::wide:
        return {stroke({{-.3f, -.85f}, {-.8f, .85f}}), stroke({{.3f, -.85f}, {.8f, .85f}}), stroke({{0, -.62f}, {0, -.38f}}),
                stroke({{0, -.1f}, {0, .18f}}), stroke({{0, .5f}, {0, .85f}})};
    case LineIcon::slash:
        return {stroke({{-.85f, -.85f}, {.85f, .85f}})};
    case LineIcon::slash_gap:
        return {stroke({{-.85f, -.85f}, {.85f, .85f}}, 3.2f)};
    case LineIcon::plus:
        return {stroke({{-.6f, 0}, {.6f, 0}}), stroke({{0, -.6f}, {0, .6f}})};
    case LineIcon::minus:
        return {stroke({{-.6f, 0}, {.6f, 0}})};
    case LineIcon::pin: { // a teardrop (the circle's tangents meet at the tip) with a hole
        const auto c = FPoint{0, -.25f};
        const auto t = std::acos(.55f / 1.13f); // circle r .55, the tip 1.13 below its centre
        auto       v = arc(c, .55f, pi_f / 2 + t, pi_f * 5 / 2 - t, 40);
        v.insert(v.begin(), FPoint{0, .88f});
        v.push_back({0, .88f});
        return {stroke(v), stroke(arc(c, .2f, 0, 2 * pi_f, 24))};
    }
    case LineIcon::camera: { // a rounded body with the viewfinder hump on top, a lens
        constexpr auto x0 = -.9f, x1 = .9f, y0 = -.4f, y1 = .72f, r = .18f;
        auto           v = std::vector<FPoint>{{.34f, y0}};
        for(const auto& a : {arc({x1 - r, y0 + r}, r, -pi_f / 2, 0, 6), arc({x1 - r, y1 - r}, r, 0, pi_f / 2, 6),
                             arc({x0 + r, y1 - r}, r, pi_f / 2, pi_f, 6), arc({x0 + r, y0 + r}, r, pi_f, pi_f * 3 / 2, 6)}) {
            v.insert(v.end(), a.begin(), a.end());
        }
        v.insert(v.end(), {{-.34f, y0}, {-.21f, -.68f}, {.21f, -.68f}, {.34f, y0}});
        return {stroke(v), stroke(arc({0, .16f}, .32f, 0, 2 * pi_f, 32))};
    }
    case LineIcon::keyboard: { // a rounded slab, a row of keys and the space bar
        constexpr auto x0 = -.92f, x1 = .92f, y0 = -.58f, y1 = .58f, r = .2f;
        auto           v = std::vector<FPoint>();
        for(const auto& a : {arc({x1 - r, y0 + r}, r, -pi_f / 2, 0, 6), arc({x1 - r, y1 - r}, r, 0, pi_f / 2, 6),
                             arc({x0 + r, y1 - r}, r, pi_f / 2, pi_f, 6), arc({x0 + r, y0 + r}, r, pi_f, pi_f * 3 / 2, 6)}) {
            v.insert(v.end(), a.begin(), a.end());
        }
        v.push_back(v.front());
        auto s = Shape{stroke(v), stroke({{-.36f, .27f}, {.36f, .27f}})};
        for(const auto x : {-.54f, -.18f, .18f, .54f}) {
            s.push_back(disc({x, -.18f}, .1f));
        }
        return s;
    }
    case LineIcon::count:
        break;
    }
    return {};
}

auto seg_dist(const FPoint p, const FPoint a, const FPoint b) -> float {
    const auto dx = b.x - a.x, dy = b.y - a.y;
    const auto l2 = dx * dx + dy * dy;
    const auto t  = l2 > 0 ? std::clamp(((p.x - a.x) * dx + (p.y - a.y) * dy) / l2, 0.f, 1.f) : 0.f;
    return std::hypot(p.x - a.x - t * dx, p.y - a.y - t * dy);
}

// coverage of pixel centre p (px) by a part already in px; w: the base stroke width (px)
auto coverage(const Part& part, const FPoint p, const float w) -> float {
    auto d = 1e9f;
    for(auto i = size_t(0); i + 1 < part.pts.size(); i += 1) {
        d = std::min(d, seg_dist(p, part.pts[i], part.pts[i + 1]));
    }
    if(!part.fill) {
        return std::clamp(w * part.width / 2 - d + .5f, 0.f, 1.f);
    }
    // closed: the last edge too; even-odd inside test
    d           = std::min(d, seg_dist(p, part.pts.back(), part.pts.front()));
    auto inside = false;
    for(auto i = size_t(0), j = part.pts.size() - 1; i < part.pts.size(); j = i++) {
        const auto& a = part.pts[i];
        const auto& b = part.pts[j];
        if((a.y > p.y) != (b.y > p.y) && p.x < (b.x - a.x) * (p.y - a.y) / (b.y - a.y) + a.x) {
            inside = !inside;
        }
    }
    return std::clamp(inside ? .5f + d : .5f - d, 0.f, 1.f);
}

constexpr auto n_sizes = int(std::size(line_icon_sizes));
constexpr auto cell_w  = line_icon_sizes[n_sizes - 1];

struct Sheet {
    GLuint tex = 0;
    int    w = 0, h = 0;
    int    row_y[n_sizes] = {};

    auto build() -> void {
        w = cell_w * int(LineIcon::count);
        for(auto s = 0; s < n_sizes; s += 1) {
            row_y[s] = h;
            h += line_icon_sizes[s];
        }
        auto px = std::vector<uint8_t>(size_t(w * h));
        for(auto s = 0; s < n_sizes; s += 1) {
            const auto size  = float(line_icon_sizes[s]);
            const auto half  = size / 2;
            const auto scale = half - 1.2f;                  // unit -> px, 1.2 px clear of the cell edge
            const auto width = std::max(1.3f, size * .085f); // the stroke weight
            for(auto i = 0; i < int(LineIcon::count); i += 1) {
                auto parts = shape(LineIcon(i));
                for(auto& part : parts) {
                    for(auto& p : part.pts) {
                        p = {half + p.x * scale, half + p.y * scale};
                    }
                }
                for(auto y = 0; y < int(size); y += 1) {
                    for(auto x = 0; x < int(size); x += 1) {
                        auto c = 0.f;
                        for(const auto& part : parts) {
                            c = std::max(c, coverage(part, {float(x) + .5f, float(y) + .5f}, width));
                        }
                        px[size_t((row_y[s] + y) * w + i * cell_w + x)] = uint8_t(std::lround(c * 255));
                    }
                }
            }
        }
        Renderer::upload(tex, w, h, px.data(), GL_ALPHA);
    }
};
} // namespace

auto draw_line_icon(const Renderer& r, const LineIcon icon, const int size, const float cx, const float cy, const Color c) -> void {
    static auto sheet = Sheet();
    static auto batch = GeomBatch();
    if(sheet.tex == 0) {
        sheet.build();
    }
    auto s = 0;
    for(auto i = 1; i < n_sizes; i += 1) {
        if(std::abs(line_icon_sizes[i] - size) < std::abs(line_icon_sizes[s] - size)) {
            s = i;
        }
    }
    const auto z  = float(line_icon_sizes[s]);
    const auto u0 = float(int(icon) * cell_w) / float(sheet.w);
    const auto v0 = float(sheet.row_y[s]) / float(sheet.h);
    batch.sprite(std::round(cx - z / 2), std::round(cy - z / 2), z, z, c, u0, v0, u0 + z / float(sheet.w), v0 + z / float(sheet.h));
    batch.flush(r, sheet.tex);
}
