#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

#include "../geo.hpp"

// Web-Mercator projection (spherical, R = 6378137 m) and the view->screen
// transform shared by the whole app and the maptile conversion tool. This header
// is deliberately SDL-free so the offline tool can include it too; it depends
// only on geo.hpp (LatLon).
//
// Conventions:
//   - mercator meters: x grows east, y grows NORTH (standard math orientation).
//   - "ground m/px" (MapView::zoom_mpp) is the real-world distance a logical
//     pixel spans on the ground at the view centre. Mercator distances are
//     stretched by sec(lat), so mercator-meters-per-pixel = zoom_mpp / cos(lat).
//   - heading is degrees, north = 0, clockwise.
//   - screen: x right, y DOWN (SDL).

namespace mapns {

struct MercPt {
    double x = 0;
    double y = 0;
};

struct ScreenPt {
    float x = 0;
    float y = 0;
};

constexpr auto merc_max = 20037508.342789244; // R * pi, the mercator world edge

inline auto to_merc(const LatLon ll) -> MercPt {
    const auto lat = std::clamp(ll.lat, -85.05112878, 85.05112878);
    const auto x   = geo::earth_radius_m * (ll.lon * geo::deg2rad);
    const auto y   = geo::earth_radius_m * std::log(std::tan(M_PI / 4.0 + (lat * geo::deg2rad) / 2.0));
    return MercPt{x, y};
}

inline auto to_latlon(const MercPt m) -> LatLon {
    const auto lon = (m.x / geo::earth_radius_m) * geo::rad2deg;
    const auto lat = (2.0 * std::atan(std::exp(m.y / geo::earth_radius_m)) - M_PI / 2.0) * geo::rad2deg;
    return LatLon{lat, lon};
}

// mercator stretch factor at a latitude (mercator meters per ground meter)
inline auto merc_scale(const double lat_deg) -> double {
    return 1.0 / std::cos(std::clamp(lat_deg, -85.0, 85.0) * geo::deg2rad);
}

// Transform from mercator meters to screen pixels for one frame. Built from a
// camera (centre, ground m/px, heading, north-up) plus the screen anchor the
// centre maps to (so heading-up can push the car low on screen). Cache the
// trig once per frame, then project many points cheaply.
struct ViewTransform {
    double cx      = 0; // centre mercator x
    double cy      = 0; // centre mercator y
    double mpp     = 1; // mercator meters per pixel (already sec(lat)-corrected)
    double cos_h   = 1; // rotation (identity for north-up)
    double sin_h   = 0;
    float  anchorx = 0; // screen position of the centre
    float  anchory = 0;

    static auto make(const LatLon center, const double zoom_mpp, const double heading_deg,
                     const bool north_up, const float anchorx, const float anchory) -> ViewTransform {
        const auto c   = to_merc(center);
        const auto mpp = zoom_mpp * merc_scale(center.lat); // ground -> mercator m/px
        const auto th  = north_up ? 0.0 : heading_deg * geo::deg2rad;
        return ViewTransform{c.x, c.y, mpp, std::cos(th), std::sin(th), anchorx, anchory};
    }

    auto project(const MercPt p) const -> ScreenPt {
        const auto dx = p.x - cx; // east
        const auto dy = p.y - cy; // north
        // screen-right = world rotated: east component after heading rotation
        const auto right = dx * cos_h - dy * sin_h;
        const auto up    = dx * sin_h + dy * cos_h;
        return ScreenPt{anchorx + float(right / mpp), anchory - float(up / mpp)};
    }

    auto project_i(const int32_t relx, const int32_t rely, const double ox, const double oy,
                   const double unit) const -> ScreenPt {
        // relx/rely are stored coordinates (decimeters relative to tile origin);
        // ox/oy is the origin in mercator meters, unit = meters per stored unit.
        return project(MercPt{ox + relx * unit, oy + rely * unit});
    }

    // Inverse of project(): screen pixel -> mercator meters. Used to compute the
    // visible mercator rectangle for culling.
    auto unproject(const float sx, const float sy) const -> MercPt {
        const auto right = (sx - anchorx) * mpp;
        const auto up    = -(sy - anchory) * mpp;
        // invert rotation (orthonormal): transpose
        const auto dx = right * cos_h + up * sin_h;
        const auto dy = -right * sin_h + up * cos_h;
        return MercPt{cx + dx, cy + dy};
    }
};

// Axis-aligned mercator rectangle covering a w*h screen viewport under a
// transform (accounts for rotation by taking the bbox of the four corners).
struct MercRect {
    double minx = 0, miny = 0, maxx = 0, maxy = 0;

    auto intersects(const double bminx, const double bminy, const double bmaxx, const double bmaxy) const -> bool {
        return !(bmaxx < minx || bminx > maxx || bmaxy < miny || bminy > maxy);
    }
};

inline auto visible_rect(const ViewTransform& t, const float w, const float h, const float margin) -> MercRect {
    const ScreenPt corners[4] = {{-margin, -margin}, {w + margin, -margin}, {w + margin, h + margin}, {-margin, h + margin}};
    auto           r          = MercRect{1e18, 1e18, -1e18, -1e18};
    for(const auto& c : corners) {
        const auto m = t.unproject(c.x, c.y);
        r.minx       = std::min(r.minx, m.x);
        r.miny       = std::min(r.miny, m.y);
        r.maxx       = std::max(r.maxx, m.x);
        r.maxy       = std::max(r.maxy, m.y);
    }
    return r;
}

} // namespace mapns
