#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <utility>
#include <vector>

#include "mapbox/earcut.hpp"

#include "../../../src/nav/map/projection.hpp"

// Geometry helpers for the offline converter, in mercator meters (doubles):
// Douglas-Peucker simplification, earcut triangulation with holes, and convex
// polygon clipping against an axis-aligned rectangle (for clipping triangles to
// tiles).

namespace maptile {

using Pt = mapns::MercPt;

struct Rect {
    double minx = 1e300, miny = 1e300, maxx = -1e300, maxy = -1e300;

    auto add(const Pt p) -> void {
        minx = std::min(minx, p.x);
        miny = std::min(miny, p.y);
        maxx = std::max(maxx, p.x);
        maxy = std::max(maxy, p.y);
    }
    auto add(const Rect& r) -> void {
        minx = std::min(minx, r.minx);
        miny = std::min(miny, r.miny);
        maxx = std::max(maxx, r.maxx);
        maxy = std::max(maxy, r.maxy);
    }
    auto valid() const -> bool {
        return minx <= maxx && miny <= maxy;
    }
    auto width() const -> double {
        return maxx - minx;
    }
    auto height() const -> double {
        return maxy - miny;
    }
};

template <class Range>
auto bounds_of(const Range& pts) -> Rect {
    auto r = Rect();
    for(const auto& p : pts) {
        r.add(p);
    }
    return r;
}

inline auto seg_dist2(const Pt p, const Pt a, const Pt b) -> double {
    const auto dx = b.x - a.x;
    const auto dy = b.y - a.y;
    const auto l2 = dx * dx + dy * dy;
    auto       t  = l2 > 0 ? ((p.x - a.x) * dx + (p.y - a.y) * dy) / l2 : 0.0;
    t             = std::clamp(t, 0.0, 1.0);
    const auto ex = p.x - (a.x + t * dx);
    const auto ey = p.y - (a.y + t * dy);
    return ex * ex + ey * ey;
}

// Douglas-Peucker; keeps both endpoints. Works for closed rings too (first ==
// last), though it may collapse tiny rings to < 4 points (caller drops those).
inline auto simplify(const Pt* const in, const size_t n, const double tol, std::vector<Pt>& out) -> void {
    out.clear();
    if(n <= 2 || tol <= 0) {
        out.assign(in, in + n);
        return;
    }
    const auto tol2  = tol * tol;
    auto       keep  = std::vector<uint8_t>(n, 0);
    auto       stack = std::vector<std::pair<size_t, size_t>>{{0, n - 1}};
    keep[0]          = 1;
    keep[n - 1]      = 1;
    while(!stack.empty()) {
        const auto [lo, hi] = stack.back();
        stack.pop_back();
        auto maxd = tol2;
        auto idx  = size_t(0);
        for(auto i = lo + 1; i < hi; i += 1) {
            const auto d = seg_dist2(in[i], in[lo], in[hi]);
            if(d > maxd) {
                maxd = d;
                idx  = i;
            }
        }
        if(idx != 0) {
            keep[idx] = 1;
            stack.push_back({lo, idx});
            stack.push_back({idx, hi});
        }
    }
    for(auto i = size_t(0); i < n; i += 1) {
        if(keep[i]) {
            out.push_back(in[i]);
        }
    }
}

inline auto ring_area(const std::vector<Pt>& r) -> double {
    auto a = 0.0;
    for(auto i = size_t(0), j = r.size() - 1; i < r.size(); j = i, i += 1) {
        a += (r[j].x - r[i].x) * (r[j].y + r[i].y);
    }
    return std::fabs(a) / 2;
}

// earcut over rings[0] (outer) + rings[1..] (holes). Rings may be closed
// (first == last) or open. Appends triangle vertices to `out`.
inline auto triangulate(const std::vector<std::vector<Pt>>& rings, std::vector<Pt>& out) -> void {
    using EPoint = std::array<double, 2>;
    auto poly    = std::vector<std::vector<EPoint>>();
    auto flat    = std::vector<Pt>();
    poly.reserve(rings.size());
    for(const auto& r : rings) {
        auto n = r.size();
        if(n >= 2 && r.front().x == r.back().x && r.front().y == r.back().y) {
            n -= 1; // earcut wants open rings
        }
        if(n < 3) {
            if(poly.empty()) {
                return; // degenerate outer ring
            }
            continue;
        }
        auto& e = poly.emplace_back();
        e.reserve(n);
        for(auto i = size_t(0); i < n; i += 1) {
            e.push_back({r[i].x, r[i].y});
            flat.push_back(r[i]);
        }
    }
    if(poly.empty()) {
        return;
    }
    const auto idx = mapbox::earcut<uint32_t>(poly);
    for(const auto i : idx) {
        out.push_back(flat[i]);
    }
}

// Sutherland-Hodgman against an axis-aligned rect. Exact for convex input
// (we only clip triangles). `tmp` is scratch.
inline auto clip_convex(std::vector<Pt>& poly, const Rect& r, std::vector<Pt>& tmp) -> void {
    const auto pass = [&](auto inside, auto cross) {
        tmp.clear();
        const auto n = poly.size();
        for(auto i = size_t(0); i < n; i += 1) {
            const auto a  = poly[i];
            const auto b  = poly[(i + 1) % n];
            const auto ia = inside(a);
            const auto ib = inside(b);
            if(ia) {
                tmp.push_back(a);
            }
            if(ia != ib) {
                tmp.push_back(cross(a, b));
            }
        }
        poly.swap(tmp);
    };
    const auto at_x = [](const Pt a, const Pt b, const double x) {
        const auto t = (x - a.x) / (b.x - a.x);
        return Pt{x, a.y + (b.y - a.y) * t};
    };
    const auto at_y = [](const Pt a, const Pt b, const double y) {
        const auto t = (y - a.y) / (b.y - a.y);
        return Pt{a.x + (b.x - a.x) * t, y};
    };
    pass([&](const Pt p) { return p.x >= r.minx; }, [&](const Pt a, const Pt b) { return at_x(a, b, r.minx); });
    if(poly.empty()) {
        return;
    }
    pass([&](const Pt p) { return p.x <= r.maxx; }, [&](const Pt a, const Pt b) { return at_x(a, b, r.maxx); });
    if(poly.empty()) {
        return;
    }
    pass([&](const Pt p) { return p.y >= r.miny; }, [&](const Pt a, const Pt b) { return at_y(a, b, r.miny); });
    if(poly.empty()) {
        return;
    }
    pass([&](const Pt p) { return p.y <= r.maxy; }, [&](const Pt a, const Pt b) { return at_y(a, b, r.maxy); });
}

inline auto polyline_length(const std::vector<Pt>& p) -> double {
    auto l = 0.0;
    for(auto i = size_t(1); i < p.size(); i += 1) {
        l += std::hypot(p[i].x - p[i - 1].x, p[i].y - p[i - 1].y);
    }
    return l;
}

// point at arc length `at` (clamped to the ends)
inline auto polyline_at(const std::vector<Pt>& p, const double at) -> Pt {
    const auto half = at;
    auto       acc  = 0.0;
    for(auto i = size_t(1); i < p.size(); i += 1) {
        const auto s = std::hypot(p[i].x - p[i - 1].x, p[i].y - p[i - 1].y);
        if(acc + s >= half && s > 0) {
            const auto t = (half - acc) / s;
            return Pt{p[i - 1].x + (p[i].x - p[i - 1].x) * t, p[i - 1].y + (p[i].y - p[i - 1].y) * t};
        }
        acc += s;
    }
    return p.empty() ? Pt{} : p.back();
}

} // namespace maptile
