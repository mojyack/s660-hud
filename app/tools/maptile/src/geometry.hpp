#pragma once
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

#include "mapbox/earcut.hpp"

#include "map/projection.hpp"

// Geometry helpers used only by the offline converter: Douglas-Peucker
// simplification, ring area/closing tests, and a thin earcut wrapper. Works in
// mercator meters (mapns::MercPt).

namespace maptile {

using Pt = mapns::MercPt;

struct DBBox {
    double minx = 1e18, miny = 1e18, maxx = -1e18, maxy = -1e18;

    auto add(const Pt p) -> void {
        minx = std::min(minx, p.x);
        miny = std::min(miny, p.y);
        maxx = std::max(maxx, p.x);
        maxy = std::max(maxy, p.y);
    }
    auto width() const -> double {
        return maxx - minx;
    }
    auto height() const -> double {
        return maxy - miny;
    }
    auto intersects(const DBBox& o) const -> bool {
        return !(o.maxx < minx || o.minx > maxx || o.maxy < miny || o.miny > maxy);
    }
};

inline auto bbox_of(const std::vector<Pt>& pts) -> DBBox {
    auto b = DBBox();
    for(const auto& p : pts) {
        b.add(p);
    }
    return b;
}

// perpendicular distance from p to segment a-b
inline auto seg_dist(const Pt p, const Pt a, const Pt b) -> double {
    const auto dx = b.x - a.x;
    const auto dy = b.y - a.y;
    const auto l2 = dx * dx + dy * dy;
    if(l2 <= 0) {
        const auto ex = p.x - a.x;
        const auto ey = p.y - a.y;
        return std::sqrt(ex * ex + ey * ey);
    }
    auto t       = ((p.x - a.x) * dx + (p.y - a.y) * dy) / l2;
    t            = std::clamp(t, 0.0, 1.0);
    const auto cx = a.x + t * dx;
    const auto cy = a.y + t * dy;
    const auto ex = p.x - cx;
    const auto ey = p.y - cy;
    return std::sqrt(ex * ex + ey * ey);
}

// Douglas-Peucker on an open polyline; keeps endpoints.
inline auto dp_simplify(const std::vector<Pt>& in, const double tol) -> std::vector<Pt> {
    if(in.size() <= 2 || tol <= 0) {
        return in;
    }
    auto keep = std::vector<uint8_t>(in.size(), 0);
    keep.front() = 1;
    keep.back()  = 1;
    auto stack = std::vector<std::pair<size_t, size_t>>{{0, in.size() - 1}};
    while(!stack.empty()) {
        const auto [lo, hi] = stack.back();
        stack.pop_back();
        auto maxd = tol;
        auto idx  = size_t(0);
        for(auto i = lo + 1; i < hi; i += 1) {
            const auto d = seg_dist(in[i], in[lo], in[hi]);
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
    auto out = std::vector<Pt>();
    for(auto i = size_t(0); i < in.size(); i += 1) {
        if(keep[i]) {
            out.push_back(in[i]);
        }
    }
    return out;
}

// twice the signed area of a ring (shoelace); sign = winding
inline auto ring_area2(const std::vector<Pt>& r) -> double {
    auto a = 0.0;
    for(auto i = size_t(0); i < r.size(); i += 1) {
        const auto& p = r[i];
        const auto& q = r[(i + 1) % r.size()];
        a += p.x * q.y - q.x * p.y;
    }
    return a;
}

// Triangulate a simple polygon ring (no holes) with earcut. Returns triangle
// vertices (3 per triangle) in mercator meters.
inline auto triangulate(const std::vector<Pt>& ring) -> std::vector<Pt> {
    auto out = std::vector<Pt>();
    if(ring.size() < 3) {
        return out;
    }
    using EPoint = std::array<double, 2>;
    auto poly    = std::vector<std::vector<EPoint>>(1);
    poly[0].reserve(ring.size());
    for(const auto& p : ring) {
        poly[0].push_back({p.x, p.y});
    }
    const auto idx = mapbox::earcut<uint32_t>(poly);
    out.reserve(idx.size());
    for(const auto i : idx) {
        out.push_back(ring[i]);
    }
    return out;
}

} // namespace maptile
