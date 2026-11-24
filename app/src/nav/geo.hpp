#pragma once
#include <algorithm>
#include <cmath>
#include <vector>

// All coordinates exchanged between components are WGS84 lat/lon in degrees.
// The Web-Mercator projection lives in the map layer (src/map/, task 04); this
// header only has the geodesy helpers the skeleton needs (distance, bearing,
// interpolation along a polyline) so DummyGnss / RouteTracker can run.
struct LatLon {
    double lat = 0; // degrees, north positive
    double lon = 0; // degrees, east positive
};

namespace geo {
constexpr auto earth_radius_m = 6378137.0;
constexpr auto deg2rad        = 3.14159265358979323846 / 180.0;
constexpr auto rad2deg        = 180.0 / 3.14159265358979323846;

// great-circle distance in meters
inline auto distance_m(const LatLon a, const LatLon b) -> double {
    const auto phi1 = a.lat * deg2rad;
    const auto phi2 = b.lat * deg2rad;
    const auto dphi = (b.lat - a.lat) * deg2rad;
    const auto dlmb = (b.lon - a.lon) * deg2rad;
    const auto h    = std::sin(dphi / 2) * std::sin(dphi / 2) +
                      std::cos(phi1) * std::cos(phi2) * std::sin(dlmb / 2) * std::sin(dlmb / 2);
    return 2 * earth_radius_m * std::asin(std::min(1.0, std::sqrt(h)));
}

// initial bearing a->b, degrees, north=0, clockwise
inline auto bearing_deg(const LatLon a, const LatLon b) -> double {
    const auto phi1 = a.lat * deg2rad;
    const auto phi2 = b.lat * deg2rad;
    const auto dl   = (b.lon - a.lon) * deg2rad;
    const auto y    = std::sin(dl) * std::cos(phi2);
    const auto x    = std::cos(phi1) * std::sin(phi2) - std::sin(phi1) * std::cos(phi2) * std::cos(dl);
    auto       deg  = std::atan2(y, x) * rad2deg;
    if(deg < 0) {
        deg += 360;
    }
    return deg;
}

// linear interpolation in lat/lon space (good enough over short legs)
inline auto lerp(const LatLon a, const LatLon b, const double t) -> LatLon {
    return LatLon{a.lat + (b.lat - a.lat) * t, a.lon + (b.lon - a.lon) * t};
}

// total length of a polyline in meters
inline auto polyline_length_m(const std::vector<LatLon>& pts) -> double {
    auto total = 0.0;
    for(auto i = 1u; i < pts.size(); i += 1) {
        total += distance_m(pts[i - 1], pts[i]);
    }
    return total;
}

// point at arc-length `s` meters along the polyline (clamped to the ends).
// writes the index of the segment start into *seg_index if non-null.
inline auto point_at_length(const std::vector<LatLon>& pts, const double s, size_t* const seg_index = nullptr) -> LatLon {
    if(pts.empty()) {
        return LatLon{};
    }
    if(pts.size() == 1 || s <= 0) {
        if(seg_index != nullptr) {
            *seg_index = 0;
        }
        return pts.front();
    }
    auto acc = 0.0;
    for(auto i = 1u; i < pts.size(); i += 1) {
        const auto seg = distance_m(pts[i - 1], pts[i]);
        if(acc + seg >= s) {
            const auto t = seg > 0 ? (s - acc) / seg : 0.0;
            if(seg_index != nullptr) {
                *seg_index = i - 1;
            }
            return lerp(pts[i - 1], pts[i], t);
        }
        acc += seg;
    }
    if(seg_index != nullptr) {
        *seg_index = pts.size() - 2;
    }
    return pts.back();
}
// signed smallest difference b - a of two bearings, degrees in (-180, 180]
// (positive = b is clockwise of a, i.e. a right turn)
inline auto angle_diff_deg(const double a, const double b) -> double {
    auto d = std::fmod(b - a, 360.0);
    if(d > 180) {
        d -= 360;
    } else if(d <= -180) {
        d += 360;
    }
    return d;
}

// the point `dist_m` meters from p in direction `bearing` (deg), local flat-earth
// approximation (fine for the few hundred meters it is used for)
inline auto offset(const LatLon p, const double bearing, const double dist_m) -> LatLon {
    const auto rad = bearing * deg2rad;
    const auto dn  = dist_m * std::cos(rad);
    const auto de  = dist_m * std::sin(rad);
    return LatLon{p.lat + dn / 110540.0, p.lon + de / (111320.0 * std::cos(p.lat * deg2rad))};
}

// distance (m) from p to segment a-b, local flat-earth approximation around a;
// writes the fraction t in [0,1] of the closest point along a-b into *t_out
inline auto segment_distance_m(const LatLon p, const LatLon a, const LatLon b, double* const t_out = nullptr) -> double {
    const auto mx   = std::cos(a.lat * deg2rad) * 111320.0;
    const auto my   = 110540.0;
    const auto bx   = (b.lon - a.lon) * mx;
    const auto by   = (b.lat - a.lat) * my;
    const auto px   = (p.lon - a.lon) * mx;
    const auto py   = (p.lat - a.lat) * my;
    const auto len2 = bx * bx + by * by;
    auto       t    = len2 > 0 ? (px * bx + py * by) / len2 : 0.0;
    t               = std::max(0.0, std::min(1.0, t));
    if(t_out != nullptr) {
        *t_out = t;
    }
    return std::hypot(px - bx * t, py - by * t);
}

// cumulative arc length (m) at each vertex of a polyline (front() == 0)
inline auto cumulative_lengths(const std::vector<LatLon>& pts) -> std::vector<double> {
    auto cum = std::vector<double>(pts.size(), 0.0);
    for(auto i = size_t(1); i < pts.size(); i += 1) {
        cum[i] = cum[i - 1] + distance_m(pts[i - 1], pts[i]);
    }
    return cum;
}

// point at arc length s using precomputed cumulative lengths (binary search);
// writes the segment start index into *seg_index if non-null
inline auto point_at(const std::vector<LatLon>& pts, const std::vector<double>& cum, const double s, size_t* const seg_index = nullptr) -> LatLon {
    if(pts.empty()) {
        return LatLon{};
    }
    if(pts.size() == 1 || s <= 0) {
        if(seg_index != nullptr) {
            *seg_index = 0;
        }
        return pts.front();
    }
    if(s >= cum.back()) {
        if(seg_index != nullptr) {
            *seg_index = pts.size() - 2;
        }
        return pts.back();
    }
    const auto it  = std::upper_bound(cum.begin(), cum.end(), s);
    const auto i   = size_t(it - cum.begin()); // cum[i-1] <= s < cum[i]
    const auto len = cum[i] - cum[i - 1];
    if(seg_index != nullptr) {
        *seg_index = i - 1;
    }
    return lerp(pts[i - 1], pts[i], len > 0 ? (s - cum[i - 1]) / len : 0.0);
}
} // namespace geo
