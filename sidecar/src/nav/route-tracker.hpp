#pragma once
#include <vector>

#include "eta-pace.hpp"
#include "nav-types.hpp"

// Snaps the own-vehicle position onto the active route, measures progress
// (remaining distance / time, distance to the next announced maneuver),
// detects going off-route, and emits guidance events (§2-9):
//   prenotice / imminent: 300 m / 100 m before an announced maneuver
//                         (1 km / 300 m when Maneuver::is_highway)
//   pass:                 20 m past it
//   arrive:               within 25 m of the destination, or at the route end
//   reroute:              > 30 m off the route for 3 s (sim time); not repeated
//                         while waiting for the new route (retried after 15 s).
//                         Not counted without a GNSS fix (Fix::gnss): in a tunnel the dead
//                         reckoning drifts (2026-12-06 log 25: 31 m in 7 s after the receiver
//                         had drifted before it), and the car can hardly leave the route there
// Joining (docs/nav-decisions.md #45): a route that starts > 12 m from the car (Valhalla puts
// the origin on the nearest road it knows: the car is in a parking lot or on a road missing
// from the map) would only come back the same from a reroute, so the car first has to reach
// it. Until then nothing is counted as off the route and nothing is announced; it ends:
//   A. within 12 m of the route, or 50 m along it while within 30 m (a road missing from the map
//      beside it, or the GNSS that far off): guided from here as usual
//   B. on a mapped road (on_road, from the map match) for 3 s but not on the route: reroute
//   C. 200 m (straight) from where this route was searched: research (silent)
// B and C need 30 m from that point, so a disagreement between the match and Valhalla's
// origin cannot repeat a search in place.
// Only maneuvers with is_guided() are announced (no "continue"/"becomes").
// When a maneuver becomes the next one already inside a threshold, only the
// latest stage is announced (e.g. 80 m after the previous turn: imminent only).
// The remaining time is the planned one scaled by the driven pace (EtaPace).
// Everything runs on the SimClock time passed to update().
struct RouteTracker {
    static constexpr auto off_dist_m    = 30.0;  // > this from the route ...
    static constexpr auto off_time_s    = 3.0;   // ... for this long => reroute
    static constexpr auto reroute_retry = 15.0;  // re-request if no new route after this (s)
    static constexpr auto arrive_m      = 25.0;  // remaining distance counted as arrived
    static constexpr auto pass_m        = 20.0;  // past a maneuver point => "pass"
    static constexpr auto pass_gap_s    = 1.5;   // after a pass, a prenotice waits this long
                                                 // (so the two chimes do not overlap)
    static constexpr auto skip_m        = 5.0;   // becomes the next maneuver closer than this: not announced
    static constexpr auto join_m        = 12.0;  // a fresh route farther than this: joining; within: joined
    static constexpr auto road_time_s   = 3.0;   // on a mapped road this long while joining => reroute (B)
    static constexpr auto research_m    = 200.0; // this far from the search point while joining => research (C)
    static constexpr auto research_gap  = 30.0;  // B / C only this far from the search point
    static constexpr auto follow_m      = 50.0;  // along the route within off_dist_m this far => joined (A)

    static auto prenotice_m(const bool hw) -> double {
        return hw ? 1000.0 : 300.0;
    }
    static auto imminent_m(const bool hw) -> double {
        return hw ? 300.0 : 100.0;
    }

    struct Stage {
        bool activated = false; // became the next maneuver
        bool prenotice = false;
        bool imminent  = false;
        bool pass      = false;
    };

    Route               route;
    std::vector<double> cum;             // cumulative length to each shape point (m)
    std::vector<double> tcum;            // cumulative travel time to each shape point (s, unscaled)
    std::vector<double> seg_brg;         // bearing of each segment
    std::vector<size_t> guided;          // indices of announced maneuvers (incl. destination), in order
    std::vector<double> g_along;         // their position along the route
    std::vector<Stage>  stage;           // per guided entry
    size_t              cur         = 0; // index into guided of the next maneuver
    double              along       = 0;
    bool                first       = true;
    bool                has         = false;
    bool                arrived     = false;
    bool                off_route   = false;
    double              off_since   = -1;    // sim time the vehicle first went > 30 m off
    bool                pending     = false; // reroute requested, waiting for a new route
    double              reroute_at  = -1;
    double              last_pass_t = -1e9;
    bool                joining     = false;
    LatLon              search_at;          // where the car was at the route's first update
    double              road_since = -1;    // sim time a mapped road was first under the car while joining
    double              near_along = -1;    // along where the car came within off_dist_m while joining
    bool                on_road    = false; // input: the car is on a mapped road (set before update())
    EtaPace             pace;               // kept across set_route(); reset for a new destination

    auto snap(const Fix& fix, double* dist_out, LatLon* snapped_out) -> double;
    auto time_at(double s) const -> double;

    auto set_route(const Route& r) -> void;

    auto clear() -> void {
        has   = false;
        route = Route{};
    }

    // advance the tracker; appends any guidance events fired this step to `out`.
    auto update(const Fix& fix, double sim_time, std::vector<GuidanceEvent>& out) -> TrackState;
};
