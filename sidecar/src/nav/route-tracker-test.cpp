// RouteTracker's off-route detection (meson test 'route-tracker')
#include <cassert>
#include <vector>

#include "geo.hpp"
#include "route-tracker.hpp"

namespace {
// a 2 km route straight north, starting at a
auto straight_route(const LatLon a) -> Route {
    auto r  = Route();
    r.shape = {a, geo::offset(a, 0, 1000), geo::offset(a, 0, 2000)};
    r.maneuvers.push_back({ManeuverType::start, TurnDir::none, 0});
    r.maneuvers.push_back({ManeuverType::destination, TurnDir::none, 2});
    r.length_m   = 2000;
    r.duration_s = 100;
    r.speed_mps  = {20, 20, 20};
    return r;
}

// drives north at 20 m/s from t0 to t1, `east(t)` m east of the route, with a GNSS fix when `gnss(t)`;
// returns the times of the reroute events
template <class East, class Gnss>
auto drive(RouteTracker& tr, const LatLon a, const double t0, const double t1, East east, Gnss gnss) -> std::vector<double> {
    auto out = std::vector<double>();
    for(auto t = t0; t < t1; t += 0.1) {
        auto f    = Fix();
        f.pos     = geo::offset(geo::offset(a, 0, 20 * t), 90, east(t));
        f.speed   = 20;
        f.heading = 0;
        f.valid   = true;
        f.gnss    = gnss(t);
        f.time    = t;
        auto ev   = std::vector<GuidanceEvent>();
        tr.update(f, t, ev);
        for(const auto& e : ev) {
            if(e.kind == GuidanceKind::reroute) {
                out.push_back(t);
            }
        }
    }
    return out;
}
} // namespace

auto main() -> int {
    const auto a = LatLon{33.9, 132.76};
    // 40 m off with a fix: rerouted 3 s later
    {
        auto tr = RouteTracker();
        tr.set_route(straight_route(a));
        const auto r = drive(tr, a, 0, 20, [](double t) { return t < 5 ? 0.0 : 40.0; }, [](double) { return true; });
        assert(r.size() == 1 && r[0] > 7.9 && r[0] < 8.2);
    }
    // a tunnel from 5 s to 15 s with the dead reckoning drifting 60 m off: no reroute inside; back on the
    // route at the fix, none after either
    {
        auto tr = RouteTracker();
        tr.set_route(straight_route(a));
        const auto tunnel = [](double t) { return t < 5 || t >= 15; };
        const auto r      = drive(tr, a, 0, 30, [](double t) { return t >= 5 && t < 15 ? 6.0 * (t - 5) : 0.0; }, tunnel);
        assert(r.empty());
    }
    // still 40 m off when the fix comes back: counted from the fix
    {
        auto tr = RouteTracker();
        tr.set_route(straight_route(a));
        const auto r = drive(tr, a, 0, 30, [](double t) { return t < 5 ? 0.0 : 40.0; }, [](double t) { return t < 5 || t >= 15; });
        assert(r.size() == 1 && r[0] > 17.9 && r[0] < 18.2);
    }
    return 0;
}
