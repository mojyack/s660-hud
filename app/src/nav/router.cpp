#include "router.hpp"

#include <cmath>

#include "geo.hpp"

auto StubRouter::solve(const RouteRequest& req) -> Route {
    auto route    = Route{};
    route.options = req.options;
    route.id      = req.id;

    // An L-shaped route: north/south along the start meridian to the goal's
    // latitude, then east/west to the goal, densified every ~8 points per leg.
    // The corner is a real left/right turn so the guidance / enlarge panel / SE
    // paths can be exercised before Valhalla is wired in.
    constexpr auto n      = 8;
    const auto     corner = LatLon{req.to.lat, req.from.lon};
    for(auto i = 0; i <= n; i += 1) {
        route.shape.push_back(geo::lerp(req.from, corner, double(i) / n));
    }
    for(auto i = 1; i <= n; i += 1) {
        route.shape.push_back(geo::lerp(corner, req.to, double(i) / n));
    }
    route.length_m   = geo::polyline_length_m(route.shape);
    route.duration_s = route.length_m / 13.9; // ~50 km/h
    route.speed_mps.assign(route.shape.size(), 13.9f);

    // turn direction from the change of bearing at the corner
    const auto b_in  = geo::bearing_deg(req.from, corner);
    const auto b_out = geo::bearing_deg(corner, req.to);
    auto       turn  = std::fmod(b_out - b_in + 540.0, 360.0) - 180.0; // -180..180, + = right
    const auto dir   = std::abs(turn) < 20 ? TurnDir::straight : turn > 0 ? TurnDir::right
                                                                          : TurnDir::left;
    const auto leg1  = geo::distance_m(req.from, corner);

    route.maneuvers.push_back(Maneuver{
        .type        = ManeuverType::start,
        .dir         = TurnDir::straight,
        .shape_index = 0,
        .length_m    = 0,
        .road_name   = "スタブ通り",
        .toward      = "",
        .is_highway  = false,
    });
    route.maneuvers.push_back(Maneuver{
        .type        = ManeuverType::turn,
        .dir         = dir,
        .shape_index = n,
        .length_m    = leg1,
        .road_name   = "県道スタブ線",
        .toward      = "道後温泉",
        .is_highway  = false,
    });
    route.maneuvers.push_back(Maneuver{
        .type        = ManeuverType::destination,
        .dir         = TurnDir::none,
        .shape_index = route.shape.size() - 1,
        .length_m    = route.length_m - leg1,
        .road_name   = "",
        .toward      = "",
        .is_highway  = false,
    });
    return route;
}
