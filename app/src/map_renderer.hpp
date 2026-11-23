#pragma once
#include <cmath>

#include "colors.hpp"
#include "geo.hpp"
#include "render/renderer.hpp"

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
    double zoom_mpp    = 6.0;   // meters per logical pixel at the center
    bool   north_up    = false; // false = heading-up (§2-5)
};

class MapRenderer {
  public:
    // draw the map filling the (0,0,w,h) logical rect
    virtual auto draw(const Renderer& r, const MapView& view, int w, int h) -> void = 0;
    virtual ~MapRenderer()                                                          = default;
};

// Skeleton stand-in for the real tile renderer.
class PlaceholderMap final : public MapRenderer {
  public:
    auto draw(const Renderer& r, const MapView& view, const int w, const int h) -> void override {
        // dark navy vertical gradient, same tones as the HUD
        r.vgrad(0, 0, float(w), float(h), colors::bg0, colors::bg1);

        // a faint grid that scrolls with the camera and rotates in heading-up mode,
        // just so motion is visible before real tiles exist.
        const auto cx   = w / 2.f;
        const auto cy   = north_up_center(view, h);
        const auto rot  = view.north_up ? 0.0 : -view.heading_deg * geo::deg2rad;
        const auto cs   = std::cos(rot);
        const auto sn   = std::sin(rot);
        const auto step = 40.f; // logical px between grid lines
        // offset the grid by the camera position so it appears to move
        const auto ox = std::fmod(float(view.center.lon * 111320.0 / view.zoom_mpp), step);
        const auto oy = std::fmod(float(view.center.lat * 111320.0 / view.zoom_mpp), step);
        const auto reach = float(w + h);
        for(auto gx = -reach; gx <= reach; gx += step) {
            draw_rot_line(r, cx, cy, cs, sn, gx - ox, -reach, gx - ox, reach);
        }
        for(auto gy = -reach; gy <= reach; gy += step) {
            draw_rot_line(r, cx, cy, cs, sn, -reach, gy - oy, reach, gy - oy);
        }
    }

  private:
    static auto north_up_center(const MapView& view, const int h) -> float {
        // heading-up puts the vehicle lower on screen (more road ahead, §2-5)
        return view.north_up ? h / 2.f : h * 0.62f;
    }

    static auto draw_rot_line(const Renderer& r, const float cx, const float cy, const double cs, const double sn,
                              const float x0, const float y0, const float x1, const float y1) -> void {
        const auto rx = [&](const float x, const float y) { return cx + float(x * cs - y * sn); };
        const auto ry = [&](const float x, const float y) { return cy + float(x * sn + y * cs); };
        r.line(rx(x0, y0), ry(x0, y0), rx(x1, y1), ry(x1, y1), 1.5f, colors::dim);
    }
};
