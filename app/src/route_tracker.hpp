#pragma once
#include <vector>

#include "nav_types.hpp"

// Snaps the own-vehicle position onto the active route, measures progress and
// distance to the next maneuver, detects going off-route, and emits guidance
// events (prenotice / imminent / pass / arrive / reroute) at the §2-9 distances.
//
// This is a working-but-simple implementation for the skeleton: it is enough to
// drive the UI (enlarge panel), the sounds, and the headless end condition
// (arrival). A later task refines the snapping / off-route hysteresis and the
// maneuver bookkeeping. Everything runs on the SimClock time passed to update().
class RouteTracker {
  private:
    struct Flags {
        bool prenotice = false;
        bool imminent  = false;
        bool pass      = false;
    };

    Route               route;
    std::vector<double> cum;        // cumulative length to each shape point (m)
    std::vector<Flags>  fired;      // per-maneuver event flags
    bool                has        = false;
    bool                arrived_   = false;
    bool                off_route  = false;
    double              off_since  = -1; // sim time the vehicle first went > 30m off
    double              reroute_at = -1; // sim time reroute last requested

    static constexpr auto off_dist_m   = 30.0; // > this from the route ...
    static constexpr auto off_time_s   = 3.0;  // ... for this long => reroute
    static constexpr auto arrive_m     = 20.0; // remaining distance counted as arrived

    // approach thresholds (§2-9)
    static auto prenotice_m(const bool hw) -> double {
        return hw ? 1000.0 : 300.0;
    }
    static auto imminent_m(const bool hw) -> double {
        return hw ? 300.0 : 100.0;
    }

    // closest point on segment a-b to p, in local meters; returns perpendicular
    // distance (m) and writes the fraction t in [0,1] along the segment.
    static auto seg_dist_m(const LatLon p, const LatLon a, const LatLon b, double* const t_out) -> double {
        const auto mx = std::cos(a.lat * geo::deg2rad) * 111320.0;
        const auto my = 110540.0;
        const auto ax = 0.0, ay = 0.0;
        const auto bx = (b.lon - a.lon) * mx, by = (b.lat - a.lat) * my;
        const auto px = (p.lon - a.lon) * mx, py = (p.lat - a.lat) * my;
        const auto dx = bx - ax, dy = by - ay;
        const auto len2 = dx * dx + dy * dy;
        auto       t    = len2 > 0 ? ((px - ax) * dx + (py - ay) * dy) / len2 : 0.0;
        t               = std::max(0.0, std::min(1.0, t));
        const auto cx   = ax + dx * t, cy = ay + dy * t;
        *t_out          = t;
        return std::hypot(px - cx, py - cy);
    }

  public:
    auto set_route(const Route& r) -> void {
        route     = r;
        has       = !route.empty();
        arrived_  = false;
        off_route = false;
        off_since = -1;
        cum.assign(route.shape.size(), 0.0);
        for(auto i = size_t(1); i < route.shape.size(); i += 1) {
            cum[i] = cum[i - 1] + geo::distance_m(route.shape[i - 1], route.shape[i]);
        }
        fired.assign(route.maneuvers.size(), Flags{});
    }

    auto clear() -> void {
        has = false;
        route = Route{};
    }

    auto active() const -> bool {
        return has;
    }

    // advance the tracker; appends any guidance events fired this step to `out`.
    auto update(const Fix& fix, const double sim_time, std::vector<GuidanceEvent>& out) -> TrackState {
        auto st = TrackState{};
        if(!has) {
            st.snapped = fix.pos;
            return st;
        }

        // snap onto the nearest segment
        auto best_d   = 1e18;
        auto best_seg = size_t(0);
        auto best_t   = 0.0;
        for(auto i = size_t(1); i < route.shape.size(); i += 1) {
            auto       t = 0.0;
            const auto d = seg_dist_m(fix.pos, route.shape[i - 1], route.shape[i], &t);
            if(d < best_d) {
                best_d   = d;
                best_seg = i - 1;
                best_t   = t;
            }
        }
        const auto along = cum[best_seg] + (cum[best_seg + 1] - cum[best_seg]) * best_t;
        st.snapped       = geo::lerp(route.shape[best_seg], route.shape[best_seg + 1], best_t);
        st.along_m       = along;
        st.remaining_m   = std::max(0.0, route.length_m - along);
        st.eta_s         = fix.speed > 0.5 ? st.remaining_m / fix.speed : st.remaining_m / 13.9;

        // next maneuver = first maneuver strictly ahead of us (skip start)
        auto nm = route.maneuvers.size();
        for(auto i = size_t(0); i < route.maneuvers.size(); i += 1) {
            const auto& m = route.maneuvers[i];
            if(m.type == ManeuverType::start) {
                continue;
            }
            const auto mcum = cum[std::min(m.shape_index, cum.size() - 1)];
            if(mcum > along + 1.0) {
                nm = i;
                break;
            }
        }
        st.next_maneuver = nm < route.maneuvers.size() ? nm : 0;
        if(nm < route.maneuvers.size()) {
            const auto& m   = route.maneuvers[nm];
            const auto  hw  = m.is_highway;
            const auto  d   = cum[std::min(m.shape_index, cum.size() - 1)] - along;
            st.dist_to_next_m = std::max(0.0, d);
            st.approaching    = st.dist_to_next_m <= prenotice_m(hw) && m.type != ManeuverType::destination;

            // fire prenotice / imminent once each as we close in
            if(!fired[nm].prenotice && st.dist_to_next_m <= prenotice_m(hw)) {
                fired[nm].prenotice = true;
                out.push_back({GuidanceKind::prenotice, sim_time, nm});
            }
            if(!fired[nm].imminent && st.dist_to_next_m <= imminent_m(hw)) {
                fired[nm].imminent = true;
                out.push_back({GuidanceKind::imminent, sim_time, nm});
            }
        }

        // pass events: any non-start maneuver whose point is now behind us
        for(auto i = size_t(0); i < route.maneuvers.size(); i += 1) {
            const auto& m = route.maneuvers[i];
            if(m.type == ManeuverType::start || m.type == ManeuverType::destination || fired[i].pass) {
                continue;
            }
            if(along >= cum[std::min(m.shape_index, cum.size() - 1)] - 1.0) {
                fired[i].pass = true;
                out.push_back({GuidanceKind::pass, sim_time, i});
            }
        }

        // off-route detection -> reroute request
        if(best_d > off_dist_m) {
            if(off_since < 0) {
                off_since = sim_time;
            }
            if(sim_time - off_since >= off_time_s && reroute_at < off_since) {
                reroute_at = sim_time;
                off_route  = true;
                out.push_back({GuidanceKind::reroute, sim_time, st.next_maneuver});
            }
        } else {
            off_since = -1;
            off_route = false;
        }
        st.on_route = !off_route;

        // arrival
        if(!arrived_ && st.remaining_m <= arrive_m) {
            arrived_ = true;
            out.push_back({GuidanceKind::arrive, sim_time, 0});
        }
        st.arrived = arrived_;
        return st;
    }
};
