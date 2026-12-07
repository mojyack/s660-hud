#include "route-tracker.hpp"

#include <algorithm>
#include <cmath>

auto RouteTracker::set_route(const Route& r) -> void {
    route       = r;
    has         = !route.empty();
    arrived     = false;
    off_route   = false;
    off_since   = -1;
    pending     = false;
    first       = true;
    joining     = false;
    road_since  = -1;
    near_along  = -1;
    last_pass_t = -1e9;
    along       = 0;
    cur         = 0;
    cum         = geo::cumulative_lengths(route.shape);
    pace.rebase();

    const auto n = route.shape.size();
    seg_brg.assign(n, 0.0);
    tcum.assign(n, 0.0);
    for(auto i = size_t(1); i < n; i += 1) {
        seg_brg[i - 1] = geo::bearing_deg(route.shape[i - 1], route.shape[i]);
        const auto v   = route.speed_mps.size() == n && route.speed_mps[i - 1] > 0.5f ? double(route.speed_mps[i - 1]) : 11.1;
        tcum[i]        = tcum[i - 1] + (cum[i] - cum[i - 1]) / v;
    }
    if(n >= 2) {
        seg_brg[n - 1] = seg_brg[n - 2];
    }

    guided.clear();
    g_along.clear();
    for(auto i = size_t(0); i < route.maneuvers.size(); i += 1) {
        const auto& m = route.maneuvers[i];
        if(!is_guided(m) || n == 0) {
            continue;
        }
        guided.push_back(i);
        g_along.push_back(cum[std::min(m.shape_index, n - 1)]);
    }
    stage.assign(guided.size(), Stage{});
}

// remaining-time model: the route's per-segment speeds, scaled so the whole
// route takes Route::duration_s (which includes turn / signal penalties)
auto RouteTracker::time_at(const double s) const -> double {
    if(cum.size() < 2) {
        return 0;
    }
    if(s >= cum.back()) {
        return tcum.back();
    }
    const auto it = std::upper_bound(cum.begin(), cum.end(), std::max(0.0, s));
    const auto i  = std::max(size_t(1), size_t(it - cum.begin()));
    const auto l  = cum[i] - cum[i - 1];
    const auto f  = l > 0 ? (s - cum[i - 1]) / l : 0.0;
    return tcum[i - 1] + (tcum[i] - tcum[i - 1]) * std::clamp(f, 0.0, 1.0);
}

// Snap onto the route near the previous position: the search window runs from
// 30 m behind to a few hundred meters ahead of the last snapped point, so a
// route that crosses or runs next to itself never pulls us backwards or ahead.
// The heading must roughly match the segment's when moving. Returns the
// distance along the route; writes the perpendicular distance and point.
auto RouteTracker::snap(const Fix& fix, double* const dist_out, LatLon* const snapped_out) -> double {
    const auto n      = route.shape.size();
    const auto moving = fix.speed > 2.0;
    const auto lo     = first ? 0.0 : along - 30.0;
    const auto hi     = first ? 3000.0 : along + std::max(250.0, fix.speed * 6.0);

    auto       best_score = 1e18;
    auto       best_d     = 1e18;
    auto       best_s     = along;
    auto       best_p     = fix.pos;
    const auto try_range  = [&](const double s0, const double s1, const bool strict_heading) {
        // first segment whose end is past s0
        auto i0 = size_t(std::upper_bound(cum.begin(), cum.end(), s0) - cum.begin());
        i0      = std::max(size_t(1), i0);
        for(auto i = i0; i < n && cum[i - 1] <= s1; i += 1) {
            auto       t  = 0.0;
            const auto d  = geo::segment_distance_m(fix.pos, route.shape[i - 1], route.shape[i], &t);
            auto       sc = d;
            if(moving && cum[i] - cum[i - 1] > 0.5) {
                const auto dh = std::abs(geo::angle_diff_deg(fix.heading, seg_brg[i - 1]));
                if(dh > 100) {
                    if(strict_heading) {
                        continue;
                    }
                    sc += 40; // going the other way: only if nothing better
                }
            }
            if(sc < best_score) {
                best_score = sc;
                best_d     = d;
                best_s     = cum[i - 1] + (cum[i] - cum[i - 1]) * t;
                best_p     = geo::lerp(route.shape[i - 1], route.shape[i], t);
            }
        }
    };
    try_range(lo, hi, false);
    // off the route: maybe we rejoined it further ahead (never behind)
    if(best_d > off_dist_m && !first) {
        const auto keep_score = best_score, keep_d = best_d, keep_s = best_s;
        const auto keep_p = best_p;
        best_score        = 1e18;
        try_range(hi, cum.back(), true);
        if(best_d > 15.0) {
            best_score = keep_score;
            best_d     = keep_d;
            best_s     = keep_s;
            best_p     = keep_p;
        }
    }
    *dist_out    = best_d;
    *snapped_out = best_p;
    return best_s;
}

auto RouteTracker::update(const Fix& fix, const double sim_time, std::vector<GuidanceEvent>& out) -> TrackState {
    auto st = TrackState{};
    if(!has) {
        st.snapped = fix.pos;
        return st;
    }
    const auto total = cum.back();

    auto d_off     = 0.0;
    along          = snap(fix, &d_off, &st.snapped);
    st.along_m     = along;
    st.off_route_m = d_off;
    st.remaining_m = std::max(0.0, total - along);
    {
        // planned time (Route::duration_s, spread by the per-segment speeds)
        // corrected by the pace driven so far; unknown while measuring
        const auto tt    = tcum.back();
        const auto scale = tt > 0 && route.duration_s > 0 ? route.duration_s / tt : 1.0;
        const auto done  = time_at(along) * scale;
        if(!arrived) {
            pace.update(sim_time, fix.speed, done, d_off <= off_dist_m);
        }
        const auto k = pace.factor();
        st.eta_s     = k ? (tt * scale - done) * *k : -1.0;
    }

    if(arrived) {
        st.arrived       = true;
        st.next_maneuver = guided.empty() ? 0 : guided.back();
        return st;
    }

    // a fresh route that starts behind us (reroute picked up late): the
    // maneuvers we are already past are done, silently
    const auto fresh = first;
    if(first) {
        while(cur < guided.size() && route.maneuvers[guided[cur]].type != ManeuverType::destination && along >= g_along[cur] + pass_m) {
            stage[cur] = Stage{true, true, true, true};
            cur += 1;
        }
        first = false;
    }

    // joining: a fresh route starting away from the car (see the header)
    if(fresh) {
        search_at = fix.pos;
        joining   = d_off > join_m;
    }
    if(joining) {
        const auto moved = geo::distance_m(fix.pos, search_at);
        road_since       = on_road && fix.gnss ? (road_since < 0 ? sim_time : road_since) : -1;
        near_along       = d_off <= off_dist_m ? (near_along < 0 ? along : near_along) : -1;
        if(d_off <= join_m || (near_along >= 0 && along - near_along >= follow_m)) {
            joining = false; // A
        } else if(!pending && moved >= research_gap && road_since >= 0 && sim_time - road_since >= road_time_s) {
            pending    = true; // B
            reroute_at = sim_time;
            out.push_back({GuidanceKind::reroute, sim_time, cur < guided.size() ? guided[cur] : 0, d_off});
        } else if(!pending && fix.gnss && moved >= research_m) {
            pending    = true; // C
            reroute_at = sim_time;
            out.push_back({GuidanceKind::research, sim_time, cur < guided.size() ? guided[cur] : 0, d_off});
        } else if(pending && sim_time - reroute_at >= reroute_retry) {
            pending = false; // no new route came: may ask again
        }
    }
    st.joining = joining;

    // off-route detection -> reroute request (once, retried while still off)
    const auto off_now = d_off > off_dist_m && !joining;
    if(joining) {
        off_since = -1;
        off_route = false;
    } else if(!fix.gnss) {
        off_since = -1; // counted again from the next fix
    } else if(off_now) {
        if(off_since < 0) {
            off_since = sim_time;
        }
        if(sim_time - off_since >= off_time_s) {
            off_route = true;
            if(!pending || sim_time - reroute_at >= reroute_retry) {
                pending    = true;
                reroute_at = sim_time;
                out.push_back({GuidanceKind::reroute, sim_time, cur < guided.size() ? guided[cur] : 0, d_off});
            }
        }
    } else {
        off_since = -1;
        off_route = false;
    }
    st.on_route  = !off_route;
    st.rerouting = pending && !joining;

    // guidance: only while we are on the road the route follows
    if(!off_now && !joining) {
        // pass: 20 m beyond the point (the destination is handled by arrival)
        while(cur < guided.size() && route.maneuvers[guided[cur]].type != ManeuverType::destination && along >= g_along[cur] + pass_m) {
            if(stage[cur].activated && !stage[cur].pass) {
                out.push_back({GuidanceKind::pass, sim_time, guided[cur], g_along[cur] - along});
                last_pass_t = sim_time;
            }
            stage[cur].pass = true;
            cur += 1;
        }
        if(cur < guided.size()) {
            const auto& m   = route.maneuvers[guided[cur]];
            auto&       sg  = stage[cur];
            const auto  d   = g_along[cur] - along;
            const auto  pre = prenotice_m(m.is_highway);
            const auto  imm = imminent_m(m.is_highway);
            // right after a pass, a prenotice waits a moment (no overlapping
            // chimes); an imminent one is urgent and does not wait
            const auto hold = sim_time - last_pass_t < pass_gap_s && d > imm;
            // when it becomes the next one inside a threshold, announce only the latest stage
            if(!hold && !sg.activated) {
                sg.activated = true;
                if(d <= imm) {
                    sg.prenotice = true; // already past the prenotice point: imminent only
                }
                if(d < skip_m) {
                    // practically at it already (a cluster of maneuvers at one
                    // junction): too late to announce, and no pass chime either
                    sg = Stage{false, true, true, false};
                }
            }
            if(hold) {
                // nothing yet
            } else if(!sg.imminent && d <= imm) {
                sg.imminent  = true;
                sg.prenotice = true;
                out.push_back({GuidanceKind::imminent, sim_time, guided[cur], d});
            } else if(!sg.prenotice && d <= pre) {
                sg.prenotice = true;
                out.push_back({GuidanceKind::prenotice, sim_time, guided[cur], d});
            }
        }
    }

    if(cur < guided.size()) {
        const auto& m     = route.maneuvers[guided[cur]];
        const auto  d     = g_along[cur] - along;
        st.next_maneuver  = guided[cur];
        st.dist_to_next_m = std::max(0.0, d);
        // enlarge panel: from the prenotice distance until passed (not for the destination)
        st.approaching = m.type != ManeuverType::destination && d <= prenotice_m(m.is_highway) && !off_route && !joining;
    } else {
        st.next_maneuver  = route.maneuvers.empty() ? 0 : route.maneuvers.size() - 1;
        st.dist_to_next_m = st.remaining_m;
    }

    // arrival: close to the destination along the route, or at its very end
    const auto to_dest = geo::distance_m(fix.pos, route.shape.back());
    if(!off_now && !joining && (st.remaining_m <= arrive_m || along >= total - 1.0 || (to_dest <= arrive_m && st.remaining_m < 200))) {
        arrived = true;
        out.push_back({GuidanceKind::arrive, sim_time, route.maneuvers.empty() ? 0 : route.maneuvers.size() - 1, to_dest});
        st.approaching = false;
    }
    st.arrived = arrived;
    return st;
}
