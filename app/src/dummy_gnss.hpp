#pragma once
#include <optional>
#include <random>
#include <string>
#include <vector>

#include "position_source.hpp"

class Router;

// Simulated GNSS for β1 (§3): drives along a route polyline like a car would.
//
// Speed model: the target speed of each stretch is the route's per-segment
// speed (speed limit, else Valhalla's estimate; task 05), else a default per
// road class. On top of that a speed profile is built on a 5 m grid:
//   - curves: curvature from the heading change over 20 m and 60 m windows,
//     capped so the lateral acceleration stays <= lat_acc (2.5 m/s^2)
//   - turn maneuvers: 20 km/h at a left/right turn (15 sharp, 10 U-turn,
//     30 slight), roundabouts 20 km/h
//   - 0 at the end of the path
// then propagated backwards with the braking deceleration (2 m/s^2) so the car
// slows down before the point instead of at it. The car accelerates at
// 1.5 m/s^2 (from 0 at the start of a drive).
//
// Deviation (D key): plan_detour() asks a Router for the road straight on at
// the next turn and divert() splices it into the driven path, so the car
// "misses the turn" and goes off-route until the app reroutes.
class DummyGnss final : public PositionSource {
  public:
    static constexpr auto accel_mps2   = 1.5;
    static constexpr auto decel_mps2   = 2.0;
    static constexpr auto lat_acc_mps2 = 2.5;
    static constexpr auto grid_m       = 5.0;

    // a replacement tail for the driven path: from `from_along` (m along the
    // current path) on, drive `shape` instead
    struct Detour {
        double                 from_along = 0;
        std::vector<LatLon>    shape;
        std::vector<float>     speed_mps;  // per shape point (may be empty)
        std::vector<uint8_t>   road_class; // per shape point (may be empty)
        std::vector<Maneuver>  maneuvers;  // of `shape` (shape_index into it), for turn slow-downs
    };

  private:
    std::vector<LatLon>  path;
    std::vector<double>  cum;     // cumulative length per path point
    std::vector<float>   limit;   // per path point: target speed of the segment starting there
    std::vector<float>   prof;    // speed profile on the grid (index k = k*grid_m along)
    std::vector<std::pair<double, double>> turn_caps; // (along m, cap m/s) of the current path

    double along     = 0; // distance travelled along `path` (m)
    double v         = 0; // current speed (m/s)
    double heading   = 0;
    double last_time = 0;
    bool   have_time = false;
    bool   paused    = false;
    bool   diverted  = false;
    LatLon fallback{34.0, 133.0};
    LatLon last_pos{34.0, 133.0};
    bool   have_pos  = false;

    double       noise_m = 0;
    std::mt19937 rng{20261123};

    auto rebuild_profile() -> void;
    auto target_speed_at(double s) const -> double;

  public:
    // feed the active route; when the vehicle is already on (within 40 m of)
    // the new route's first stretch it continues from there at its current
    // speed (reroutes), otherwise it starts from the route's start at rest
    auto set_route(const Route& route) -> void;

    // splice a detour into the path (see Detour). Speed is kept.
    auto divert(const Detour& d) -> void;

    auto set_fallback(const LatLon p) -> void {
        fallback = p;
        if(!have_pos) {
            last_pos = p;
        }
    }

    // paused: report speed 0 (the internal speed is kept for the resume)
    auto set_paused(const bool p) -> void {
        paused = p;
    }

    // add gaussian noise (sigma, m) to the reported position; 0 = off (default)
    auto set_noise(const double sigma_m) -> void {
        noise_m = sigma_m;
    }

    auto distance_along() const -> double {
        return along;
    }

    auto route_length() const -> double {
        return cum.empty() ? 0.0 : cum.back();
    }

    auto is_diverted() const -> bool {
        return diverted;
    }

    // current target (profile) speed at the vehicle position, m/s (for logs)
    auto target_speed() const -> double {
        return target_speed_at(along);
    }

    // speed limit (route speed) of the segment the vehicle is on, m/s (for logs)
    auto limit_speed() const -> double;

    auto sample(double sim_time) -> Fix override;

    // has the vehicle reached the end of the driven path?
    auto at_end() const -> bool {
        return !cum.empty() && along >= cum.back() - 0.5;
    }
};

// Result of planning a "missed turn" for the D key.
struct DetourPlan {
    DummyGnss::Detour detour;
    size_t            maneuver = 0; // index into route.maneuvers of the turn that is missed
    std::string       how;          // "straight", "straight+25", "opposite", "synthetic", ...
    double            dist_ahead_m = 0; // distance from the vehicle to that maneuver
};

// Plan the D-key deviation: at the next turn-like maneuver at least a braking
// distance ahead of `along_now` on `route`, ask `router` (synchronously) for a
// route from 30 m before the maneuver to a point 250-400 m straight on (heading
// constrained), and accept it if it leaves the planned route at the maneuver.
// Falls back to turning the other way, then to a synthetic straight line.
// Returns nullopt if there is no maneuver to miss.
auto plan_detour(Router& router, const Route& route, double along_now, double speed_mps, const SearchOptions& opts) -> std::optional<DetourPlan>;
