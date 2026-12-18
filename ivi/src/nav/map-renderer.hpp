#pragma once
#include <cmath>

#include "../core/colors.hpp"
#include "../core/render/renderer.hpp"
#include "geo.hpp"

// The map layer. The real renderer (mmap'd tiles, roads/water/coastline) is built
// by task 04 in src/map/; it must implement this interface so the app can draw it
// without knowing about projection. Until then PlaceholderMap paints the dark
// background and a faint moving grid, so the camera motion / heading rotation are
// visible in recordings and the overlays have something to sit on.
//
// NOTE for task 04: provide a class deriving from MapRenderer (e.g. TileMap) and
// hand the app a std::unique_ptr<MapRenderer> in its place. The projection
// (Web-Mercator, DECISIONS #4) lives entirely behind this interface.
struct MapView {
    LatLon center;              // where the camera looks (own vehicle)
    double heading_deg = 0;     // vehicle heading, deg (north=0, cw)
    double zoom_mpp    = 6.0;   // ground meters per logical pixel at the center
    bool   north_up    = false; // false = heading-up (§2-5)
    // screen position (logical px) that `center` maps to. <0 = default:
    // x = w/2, y = h/2 (north-up) or h*0.62 (heading-up, car low on screen).
    // The app moves it to the right half while the enlarge panel is open, and
    // to the panel centre for the enlarged view (drawn under a clip rect).
    float anchor_x = -1;
    float anchor_y = -1;

    auto anchor(const int w, const int h) const -> FPoint {
        return FPoint{anchor_x >= 0 ? anchor_x : w * 0.5f,
                      anchor_y >= 0 ? anchor_y : (north_up ? h * 0.5f : h * 0.62f)};
    }
};

struct MapRenderer {
    // draw the map covering the (0,0,w,h) logical rect (the caller may set a
    // clip rect to confine it, e.g. the enlarge panel). Use view.anchor(w, h)
    // as the screen position of view.center.
    virtual auto draw(const Renderer& r, const MapView& view, int w, int h) -> void = 0;

    // lat/lon -> logical screen px under `view`; the app uses it to draw the
    // route overlay and markers on top of the map. The default is a local
    // tangent-plane approximation (good to well under a pixel across the
    // screen); a mercator-based renderer should override it so overlays line up
    // exactly with its geometry.
    virtual auto project(const MapView& view, const int w, const int h, const LatLon p) const -> FPoint {
        const auto a   = view.anchor(w, h);
        const auto e   = (p.lon - view.center.lon) * geo::deg2rad * geo::earth_radius_m * std::cos(view.center.lat * geo::deg2rad);
        const auto n   = (p.lat - view.center.lat) * geo::deg2rad * geo::earth_radius_m;
        const auto th  = view.north_up ? 0.0 : view.heading_deg * geo::deg2rad;
        const auto rgt = e * std::cos(th) - n * std::sin(th);
        const auto up  = e * std::sin(th) + n * std::cos(th);
        return FPoint{a.x + float(rgt / view.zoom_mpp), a.y - float(up / view.zoom_mpp)};
    }

    virtual ~MapRenderer() = default;
};

// Skeleton stand-in for the real tile renderer: dark navy gradient plus a
// world-fixed grid (every ~40px, snapped to a round ground distance) projected
// with project(), so it scrolls/rotates exactly like the route overlay.
struct PlaceholderMap final : MapRenderer {
    auto draw(const Renderer& r, const MapView& view, const int w, const int h) -> void override {
        r.vgrad(0, 0, float(w), float(h), colors::bg0, colors::bg1);

        const auto m_per_deg_lat = geo::deg2rad * geo::earth_radius_m;
        const auto m_per_deg_lon = m_per_deg_lat * std::cos(view.center.lat * geo::deg2rad);
        const auto step_m        = std::pow(2.0, std::round(std::log2(40.0 * view.zoom_mpp)));
        const auto reach_m       = (w + h) * view.zoom_mpp;
        const auto n             = int(reach_m / step_m) + 1;
        const auto dlat          = step_m / m_per_deg_lat;
        const auto dlon          = step_m / m_per_deg_lon;
        const auto lat0          = std::floor(view.center.lat / dlat) * dlat;
        const auto lon0          = std::floor(view.center.lon / dlon) * dlon;
        auto       b             = GeomBatch();
        for(auto i = -n; i <= n; i += 1) {
            // meridian-like line (constant lon) and parallel-like line (constant lat)
            const auto lon = lon0 + i * dlon;
            const auto lat = lat0 + i * dlat;
            const auto p0  = project(view, w, h, LatLon{lat0 - n * dlat, lon});
            const auto p1  = project(view, w, h, LatLon{lat0 + n * dlat, lon});
            const auto p2  = project(view, w, h, LatLon{lat, lon0 - n * dlon});
            const auto p3  = project(view, w, h, LatLon{lat, lon0 + n * dlon});
            b.line(p0, p1, 2.f, colors::grid);
            b.line(p2, p3, 2.f, colors::grid);
        }
        b.flush(r);
    }
};
