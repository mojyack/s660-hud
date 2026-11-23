#pragma once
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
} // namespace geo
