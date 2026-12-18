// RouteTracker's off-route detection and joining (meson test 'route-tracker')
#include <algorithm>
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

// one step at `pos`; returns the kinds of the events
auto step(RouteTracker& tr, const LatLon pos, const double t, const double speed, const double heading, const bool on_road,
          TrackState* const st = nullptr) -> std::vector<GuidanceKind> {
    auto f        = Fix();
    f.pos         = pos;
    f.speed       = speed;
    f.heading     = heading;
    f.valid       = true;
    f.gnss        = true;
    f.time        = t;
    tr.on_road    = on_road;
    auto       ev = std::vector<GuidanceEvent>();
    const auto s  = tr.update(f, t, ev);
    if(st != nullptr) {
        *st = s;
    }
    auto kinds = std::vector<GuidanceKind>();
    for(const auto& e : ev) {
        kinds.push_back(e.kind);
    }
    return kinds;
}

auto count(const std::vector<GuidanceKind>& v, const GuidanceKind k) -> size_t {
    return size_t(std::ranges::count(v, k));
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
    // joining (route-tracker.hpp): parked 33 m east of the route's start, off the roads, for a minute:
    // no reroute, nothing announced; then onto the route: guided from there, no reroute
    {
        auto r = straight_route(a); // with a right turn at 1 km
        r.maneuvers.insert(r.maneuvers.begin() + 1, Maneuver{ManeuverType::turn, TurnDir::right, 1});
        auto tr = RouteTracker();
        tr.set_route(r);
        auto ev = std::vector<GuidanceKind>();
        auto st = TrackState();
        for(auto t = 0.0; t < 60; t += 0.1) {
            const auto k = step(tr, geo::offset(a, 90, 33), t, 0, 0, false, &st);
            ev.insert(ev.end(), k.begin(), k.end());
            assert(st.joining);
        }
        // out of the lot: west onto the route (2 m/s), then north on it
        for(auto t = 60.0; t < 80; t += 0.1) {
            const auto e = std::max(0.0, 33 - 2 * (t - 60));
            const auto k = step(tr, geo::offset(geo::offset(a, 0, 20), 90, e), t, 2, e > 0 ? 270 : 0, e <= 5, &st);
            ev.insert(ev.end(), k.begin(), k.end());
        }
        assert(!st.joining);
        assert(ev.empty());
        for(auto t = 80.0; t < 150; t += 0.1) {
            const auto k = step(tr, geo::offset(a, 0, 20 + 15 * (t - 80)), t, 15, 0, true, &st);
            ev.insert(ev.end(), k.begin(), k.end());
        }
        assert(count(ev, GuidanceKind::reroute) == 0 && count(ev, GuidanceKind::research) == 0);
        assert(count(ev, GuidanceKind::prenotice) == 1 && count(ev, GuidanceKind::imminent) == 1 && count(ev, GuidanceKind::pass) == 1);
    }
    // B: out of the lot onto another mapped road (40 m east of the route, going north): one reroute after
    // 3 s on it; the road under the car does not count before the car has moved 30 m from where the route
    // was searched
    {
        auto tr = RouteTracker();
        tr.set_route(straight_route(a));
        auto ev      = std::vector<GuidanceKind>();
        auto first_t = -1.0;
        for(auto t = 0.0; t < 20; t += 0.1) {
            const auto k = step(tr, geo::offset(geo::offset(a, 90, 40), 0, 5 * t), t, 5, 0, true);
            if(count(k, GuidanceKind::reroute) > 0 && first_t < 0) {
                first_t = t;
            }
            ev.insert(ev.end(), k.begin(), k.end());
        }
        // 30 m at 5 m/s: 6 s, but the road timer starts at once: reroute at 6 s
        assert(count(ev, GuidanceKind::reroute) == 1 && first_t > 5.9 && first_t < 6.2);
    }
    // C: on a road missing from the map (no mapped road), driving away from the route: one quiet research
    // at 200 m from the search point, none in place
    {
        auto tr = RouteTracker();
        tr.set_route(straight_route(a));
        auto ev = std::vector<GuidanceKind>();
        auto at = -1.0;
        for(auto t = 0.0; t < 30; t += 0.1) {
            const auto k = step(tr, geo::offset(a, 90, 33 + 10 * t), t, 10, 90, false);
            if(count(k, GuidanceKind::research) > 0 && at < 0) {
                at = t;
            }
            ev.insert(ev.end(), k.begin(), k.end());
        }
        assert(count(ev, GuidanceKind::research) == 1 && count(ev, GuidanceKind::reroute) == 0 && at > 19.9 && at < 20.2);
    }
    // A by following: a road missing from the map 20 m beside the route (no mapped road): joined after 50 m
    // along it, no search
    {
        auto tr = RouteTracker();
        tr.set_route(straight_route(a));
        auto ev = std::vector<GuidanceKind>();
        auto st = TrackState();
        auto at = -1.0;
        for(auto t = 0.0; t < 10; t += 0.1) {
            const auto k = step(tr, geo::offset(geo::offset(a, 90, 20), 0, 10 * t), t, 10, 0, false, &st);
            if(!st.joining && at < 0) {
                at = t;
            }
            ev.insert(ev.end(), k.begin(), k.end());
        }
        assert(ev.empty() && at > 4.9 && at < 5.3);
    }
    // a fresh route close to the car (within 12 m): not joining
    {
        auto tr = RouteTracker();
        tr.set_route(straight_route(a));
        auto st = TrackState();
        step(tr, geo::offset(a, 90, 8), 0, 0, 0, false, &st);
        assert(!st.joining);
    }
    return 0;
}
