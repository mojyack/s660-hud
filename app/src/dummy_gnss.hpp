#pragma once
#include "position_source.hpp"

// Simulates driving along a route for β1 (§3). Given a route polyline it walks
// along it at roughly the speed limit, slowing before sharp curves, and reports
// the resulting position/heading/speed. When asked to "deviate" (D key), it
// steers off the route after the next maneuver so reroute can be exercised.
//
// This is a STUB for the skeleton: set_route()/sample() work, but the speed model
// and curve slow-down are intentionally simple; task for DummyGnss proper will
// refine them. With no route it holds a fixed position (or crawls a short line)
// so the renderer still has something to follow.
class DummyGnss final : public PositionSource {
  private:
    std::vector<LatLon> path;        // the polyline being driven
    double              total_len = 0;
    double              along     = 0;   // distance travelled (m)
    double              last_time = 0;
    double              cruise_mps = 13.9; // ~50 km/h default
    bool                deviating  = false;
    double              deviate_off = 0;   // lateral offset while deviating (deg)
    LatLon              fallback{34.0, 133.0};
    std::vector<float>  speeds;          // per shape point target speed (task 05: Route::speed_mps)
    size_t              cur_seg = 0;     // segment of the last sample

  public:
    // feed the active route shape; resets progress to the start
    auto set_route(const std::vector<LatLon>& shape, const std::vector<float>& speed_mps = {}) -> void {
        path      = shape;
        speeds    = speed_mps.size() == shape.size() ? speed_mps : std::vector<float>();
        cur_seg   = 0;
        total_len = geo::polyline_length_m(path);
        along     = 0;
        deviating = false;
        deviate_off = 0;
        if(!path.empty()) {
            fallback = path.front();
        }
    }

    auto set_fallback(const LatLon p) -> void {
        fallback = p;
    }

    // request a deviation: from now on drift sideways off the route
    auto deviate() -> void {
        deviating = true;
    }

    auto reset_progress() -> void {
        along       = 0;
        cur_seg     = 0;
        deviating   = false;
        deviate_off = 0;
    }

    auto distance_along() const -> double {
        return along;
    }

    auto route_length() const -> double {
        return total_len;
    }

    auto sample(const double sim_time) -> Fix override {
        auto fix = Fix{};
        fix.time = sim_time;
        if(path.size() < 2) {
            fix.pos     = fallback;
            fix.heading = 0;
            fix.speed   = 0;
            fix.valid   = true;
            last_time   = sim_time;
            return fix;
        }

        const auto dt = sim_time - last_time;
        last_time     = sim_time;
        // task 05: drive at the route's per-stretch speed when known (still a stub)
        const auto v = cur_seg < speeds.size() ? double(speeds[cur_seg]) : cruise_mps;
        if(dt > 0 && dt < 10) {
            along += v * dt;
        }
        if(along > total_len) {
            along = total_len;
        }

        auto       seg = size_t(0);
        const auto p   = geo::point_at_length(path, along, &seg);
        cur_seg        = seg;
        // heading of the current segment (stays valid at the very end, where
        // p coincides with the last vertex)
        const auto hd = geo::bearing_deg(path[seg], path[std::min(seg + 1, path.size() - 1)]);

        auto out = p;
        if(deviating) {
            // drift perpendicular to the heading to leave the road
            deviate_off += (dt > 0 && dt < 10 ? dt : 0) * 0.00002; // ~2m/s sideways
            const auto rad = (hd + 90) * geo::deg2rad;
            out.lat += deviate_off * std::cos(rad);
            out.lon += deviate_off * std::sin(rad) / std::cos(p.lat * geo::deg2rad);
        }

        fix.pos     = out;
        fix.heading = hd;
        fix.speed   = v;
        fix.valid   = true;
        return fix;
    }

    // has the vehicle reached the end of the driven path?
    auto at_end() const -> bool {
        return total_len > 0 && along >= total_len - 1.0;
    }
};
