#include "dummy-gnss.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>

#include "../core/log.hpp"
#include "router.hpp"

namespace {
// default target speed per Valhalla road class when the route has no speeds
// (km/h; 0 motorway .. 7 service/other)
constexpr float class_kmh[]  = {80, 60, 50, 50, 40, 30, 30, 20};
constexpr auto  fallback_kmh = 40.f;

auto default_speed(const std::vector<uint8_t>& road_class, const size_t i) -> float {
    if(i < road_class.size() && road_class[i] < std::size(class_kmh)) {
        return class_kmh[road_class[i]] / 3.6f;
    }
    return fallback_kmh / 3.6f;
}

// slow-down cap (m/s) at a maneuver point, or <0 for none (curvature decides)
auto maneuver_cap(const Maneuver& m) -> double {
    if(m.type == ManeuverType::roundabout) {
        return 20 / 3.6;
    }
    if(m.type != ManeuverType::turn) {
        return -1;
    }
    switch(m.dir) {
    case TurnDir::left:
    case TurnDir::right:
        return 20 / 3.6;
    case TurnDir::sharp_left:
    case TurnDir::sharp_right:
        return 15 / 3.6;
    case TurnDir::uturn:
        return 10 / 3.6;
    case TurnDir::slight_left:
    case TurnDir::slight_right:
        return 30 / 3.6;
    default:
        return -1;
    }
}

// per-point target speed of a shape (speed_mps, else per road class)
auto limits_for(const size_t n, const std::vector<float>& speed, const std::vector<uint8_t>& road_class) -> std::vector<float> {
    auto out = std::vector<float>(n);
    for(auto i = size_t(0); i < n; i += 1) {
        out[i] = speed.size() == n && speed[i] > 0.5f ? speed[i] : default_speed(road_class, i);
    }
    return out;
}

// turn caps (along, cap) of maneuvers on a shape whose vertex i is at cum[i + base]
auto caps_for(const std::vector<Maneuver>& ms, const std::vector<double>& cum, const size_t base, const size_t n_shape,
              std::vector<std::pair<double, double>>& out) -> void {
    for(const auto& m : ms) {
        const auto cap = maneuver_cap(m);
        if(cap < 0 || n_shape == 0) {
            continue;
        }
        const auto idx = base + std::min(m.shape_index, n_shape - 1);
        if(idx < cum.size()) {
            out.emplace_back(cum[idx], cap);
        }
    }
}

// distance from p to the part of a polyline between arc lengths s0..s1
auto dist_to_range(const LatLon p, const std::vector<LatLon>& pts, const std::vector<double>& cum, const double s0, const double s1) -> double {
    auto best = 1e18;
    for(auto i = size_t(1); i < pts.size(); i += 1) {
        if(cum[i] < s0) {
            continue;
        }
        if(cum[i - 1] > s1) {
            break;
        }
        best = std::min(best, geo::segment_distance_m(p, pts[i - 1], pts[i]));
    }
    return best;
}
} // namespace

auto DummyGnss::rebuild_profile() -> void {
    cum = geo::cumulative_lengths(path);
    prof.clear();
    if(path.size() < 2) {
        return;
    }
    const auto total = cum.back();
    const auto n     = size_t(total / grid_m) + 2;
    prof.assign(n, 0.f);

    // grid positions, headings, and the speed limit
    auto pos = std::vector<LatLon>(n);
    auto hd  = std::vector<double>(n, 0.0);
    for(auto k = size_t(0); k < n; k += 1) {
        auto seg = size_t(0);
        pos[k]   = geo::point_at(path, cum, std::min(k * grid_m, total), &seg);
        prof[k]  = limit[std::min(seg, limit.size() - 1)];
    }
    for(auto k = size_t(0); k + 1 < n; k += 1) {
        hd[k] = geo::distance_m(pos[k], pos[k + 1]) > 0.5 ? geo::bearing_deg(pos[k], pos[k + 1]) : (k > 0 ? hd[k - 1] : 0.0);
    }
    hd[n - 1] = n > 1 ? hd[n - 2] : 0.0;

    // curves: heading change over 20 m and 60 m windows -> radius -> speed
    // for a lateral acceleration of lat_acc
    for(const auto w : {size_t(2), size_t(6)}) {
        for(auto k = w; k + w < n; k += 1) {
            const auto dth = std::abs(geo::angle_diff_deg(hd[k - w], hd[k + w - 1])) * geo::deg2rad;
            if(dth < 1e-3) {
                continue;
            }
            const auto radius = 2.0 * double(w) * grid_m / dth;
            const auto cap    = std::max(3.5, std::sqrt(lat_acc_mps2 * radius));
            prof[k]           = std::min(prof[k], float(cap));
        }
    }
    // turn maneuvers: fixed slow speed through the junction
    for(const auto& [s, cap] : turn_caps) {
        const auto k0 = size_t(std::max(0.0, (s - 8) / grid_m));
        const auto k1 = std::min(n - 1, size_t(std::max(0.0, (s + 8) / grid_m)));
        for(auto k = k0; k <= k1; k += 1) {
            prof[k] = std::min(prof[k], float(cap));
        }
    }
    // stop at the end
    for(auto k = size_t(total / grid_m) + 1; k < n; k += 1) {
        prof[k] = 0;
    }
    // braking: approach every cap at <= decel
    for(auto k = n - 1; k-- > 0;) {
        prof[k] = std::min(prof[k], float(std::sqrt(double(prof[k + 1]) * prof[k + 1] + 2 * decel_mps2 * grid_m)));
    }
}

auto DummyGnss::target_speed_at(const double s) const -> double {
    if(prof.empty()) {
        return 0;
    }
    const auto x = std::max(0.0, s / grid_m);
    const auto k = std::min(prof.size() - 1, size_t(x));
    if(k + 1 >= prof.size()) {
        return prof[k];
    }
    // interpolate v^2 (constant deceleration is linear in v^2 over distance)
    const auto f = x - double(k);
    const auto a = double(prof[k]) * prof[k];
    const auto b = double(prof[k + 1]) * prof[k + 1];
    return std::sqrt(std::max(0.0, a + (b - a) * f));
}

auto DummyGnss::set_route(const Route& route) -> void {
    const auto prev_have = have_pos && path.size() >= 2;
    path                 = route.shape;
    limit                = limits_for(path.size(), route.speed_mps, route.road_class);
    turn_caps.clear();
    diverted = false;
    cum      = geo::cumulative_lengths(path);
    caps_for(route.maneuvers, cum, 0, path.size(), turn_caps);
    rebuild_profile();

    // continue from where we are if the new route starts under us (reroute)
    auto best_d = 1e18;
    auto best_s = 0.0;
    if(prev_have) {
        for(auto i = size_t(1); i < path.size() && cum[i - 1] < 3000; i += 1) {
            auto       t = 0.0;
            const auto d = geo::segment_distance_m(last_pos, path[i - 1], path[i], &t);
            const auto b = geo::bearing_deg(path[i - 1], path[i]);
            if(v > 1 && std::abs(geo::angle_diff_deg(heading, b)) > 90) {
                continue;
            }
            if(d < best_d) {
                best_d = d;
                best_s = cum[i - 1] + (cum[i] - cum[i - 1]) * t;
            }
        }
    }
    if(best_d < 40) {
        along = best_s;
    } else {
        along = 0;
        v     = 0;
    }
    if(!path.empty() && !have_pos) {
        fallback = path.front();
    }
}

auto DummyGnss::divert(const Detour& d) -> void {
    if(path.size() < 2 || d.shape.size() < 2) {
        return;
    }
    auto       seg   = size_t(0);
    const auto from  = std::clamp(d.from_along, 0.0, cum.back());
    const auto joint = geo::point_at(path, cum, from, &seg);

    auto np = std::vector<LatLon>(path.begin(), path.begin() + long(seg) + 1);
    auto nl = std::vector<float>(limit.begin(), limit.begin() + long(seg) + 1);
    if(geo::distance_m(np.back(), joint) > 0.5) {
        np.push_back(joint);
        nl.push_back(limit[seg]);
    }
    const auto dl   = limits_for(d.shape.size(), d.speed_mps, d.road_class);
    const auto skip = geo::distance_m(np.back(), d.shape.front()) < 1.0 ? size_t(1) : size_t(0);
    // index in the new path of d.shape[0] (or of the joint, when it was skipped)
    const auto base = np.size() - skip;
    for(auto i = skip; i < d.shape.size(); i += 1) {
        np.push_back(d.shape[i]);
        nl.push_back(dl[i]);
    }
    path  = std::move(np);
    limit = std::move(nl);
    cum   = geo::cumulative_lengths(path);
    // keep the slow-downs behind the joint (the missed turn is not slowed for)
    std::erase_if(turn_caps, [&](const auto& c) { return c.first > from - 1.0; });
    caps_for(d.maneuvers, cum, base, d.shape.size(), turn_caps);
    rebuild_profile();
    diverted = true;
}

DummyGnss::DummyGnss() {
    if(const auto* const env = std::getenv("NAV_GNSS_NOISE"); env != nullptr) {
        noise_m = std::atof(env);
    }
}

auto DummyGnss::add_noise(Fix& fix, const double dt) -> void {
    if(noise_m <= 0) {
        return;
    }
    auto       g = std::normal_distribution(0.0, 1.0);
    const auto a = std::exp(-dt / 30.0); // Ornstein-Uhlenbeck with sigma noise_m
    const auto w = noise_m * std::sqrt(1 - a * a);
    bias_e       = bias_e * a + w * g(rng);
    bias_n       = bias_n * a + w * g(rng);
    fix.pos.lat += bias_n / 110540.0;
    fix.pos.lon += bias_e / (111320.0 * std::cos(fix.pos.lat * geo::deg2rad));
    fix.accuracy = noise_m;
}

auto DummyGnss::sample(const double sim_time) -> Fix {
    auto fix  = Fix{};
    fix.time  = sim_time;
    fix.valid = true;
    auto dt   = have_time ? sim_time - last_time : 0.0;
    last_time = sim_time;
    have_time = true;
    if(dt < 0 || dt > 10) {
        dt = 0;
    }

    if(path.size() < 2) {
        fix.pos     = have_pos ? last_pos : fallback;
        fix.heading = heading;
        fix.speed   = 0;
        add_noise(fix, dt);
        return fix;
    }
    const auto dt_all = dt;

    const auto total = cum.back();
    // integrate in <= 0.1 s steps (headless x16 frames are 0.53 s)
    while(dt > 1e-9) {
        const auto h   = std::min(dt, 0.1);
        const auto tgt = std::max(target_speed_at(along), along < total - 0.3 ? 0.5 : 0.0); // never stall short of the end
        if(v < tgt) {
            v = std::min(tgt, v + accel_mps2 * h);
        } else {
            v = std::max(tgt, v - 3.5 * h); // a little harder than planned, after a route change
        }
        along = std::min(total, along + v * h);
        if(along >= total) {
            v = 0;
        }
        dt -= h;
    }

    const auto p = geo::point_at(path, cum, along);
    // heading over +-4 m, so a polyline vertex turns the car smoothly
    const auto a = std::max(0.0, std::min(along - 4, total - 8));
    const auto b = std::min(total, a + 8);
    if(b - a > 1) {
        const auto pa = geo::point_at(path, cum, a);
        const auto pb = geo::point_at(path, cum, b);
        if(geo::distance_m(pa, pb) > 0.5) {
            heading = geo::bearing_deg(pa, pb);
        }
    }
    last_pos = p;
    have_pos = true;

    fix.pos     = p;
    fix.heading = heading;
    fix.speed   = paused ? 0.0 : v;
    add_noise(fix, dt_all);
    return fix;
}

auto plan_detour(Router& router, const Route& route, const double along_now, const double speed_mps, const SearchOptions& opts) -> std::optional<DetourPlan> {
    if(route.shape.size() < 2) {
        return std::nullopt;
    }
    const auto& shape = route.shape;
    const auto  cum   = geo::cumulative_lengths(shape);
    const auto  total = cum.back();
    const auto  at    = [&](const double s) { return geo::point_at(shape, cum, std::clamp(s, 0.0, total)); };

    // the next turn-like maneuver we can still "miss" (beyond braking distance)
    const auto min_ahead = std::max(60.0, speed_mps * speed_mps / (2 * DummyGnss::decel_mps2) + 30);
    auto       mi        = route.maneuvers.size();
    auto       s_m       = 0.0;
    for(auto i = size_t(0); i < route.maneuvers.size(); i += 1) {
        const auto& m = route.maneuvers[i];
        if(!is_guided(m) || m.type == ManeuverType::destination || m.type == ManeuverType::roundabout) {
            continue;
        }
        const auto s = cum[std::min(m.shape_index, cum.size() - 1)];
        if(s - along_now >= min_ahead) {
            mi  = i;
            s_m = s;
            break;
        }
    }
    if(mi >= route.maneuvers.size()) {
        return std::nullopt;
    }

    const auto from_s = std::max(along_now + 1, s_m - 30);
    const auto p_from = at(from_s);
    const auto p_m    = at(s_m);
    const auto in_b   = geo::bearing_deg(at(std::max(from_s, s_m - 15)), p_m);
    const auto out_b  = geo::bearing_deg(p_m, at(s_m + 25));
    const auto turn   = geo::angle_diff_deg(in_b, out_b); // >0: the route turns right
    const auto h_from = geo::bearing_deg(p_from, at(from_s + 8));
    const auto lead   = s_m - from_s; // detour arc length up to the maneuver point
    // a ramp / fork / slight turn separates from the main road gradually
    // (hundreds of meters at a motorway exit), a real turn right away
    const auto& mm        = route.maneuvers[mi];
    const auto  gradual   = mm.type == ManeuverType::exit || mm.type == ManeuverType::fork || mm.type == ManeuverType::merge ||
                            mm.dir == TurnDir::slight_left || mm.dir == TurnDir::slight_right;
    const auto  max_after = gradual ? 700.0 : 150.0;

    struct Cand {
        double      rel;
        double      dist;
        const char* how;
    };
    const auto opp   = turn > 0 ? -90.0 : 90.0;
    const auto cands = std::array{
        Cand{0, 400, "straight"},
        Cand{0, 250, "straight"},
        Cand{25, 350, "straight+25"},
        Cand{-25, 350, "straight-25"},
        Cand{opp, 300, "opposite"},
        Cand{opp, 150, "opposite"},
    };
    for(const auto& c : cands) {
        auto req    = RouteRequest{};
        req.from    = p_from;
        req.to      = geo::offset(p_m, in_b + c.rel, c.dist);
        req.options = opts;
        req.heading = h_from;
        auto r      = router.solve(req);
        if(!r.error.empty() || r.empty()) {
            LOG_DEBUG(logger, "detour {}: no route ({})", c.how, r.error);
            continue;
        }
        // must leave the planned route at the maneuver (not before, not much
        // after), and then stay off it for a while
        const auto dcum    = geo::cumulative_lengths(r.shape);
        auto       diverge = -1.0;
        for(auto j = size_t(0); j < r.shape.size(); j += 1) {
            if(dist_to_range(r.shape[j], shape, cum, from_s - 50, s_m + max_after + 500) > 25) {
                diverge = dcum[j];
                break;
            }
        }
        if(diverge < lead - 20 || diverge > lead + max_after || dcum.back() < diverge + 60) {
            LOG_DEBUG(logger, "detour {}: rejected (diverges at {:.0f} m, lead {:.0f} m, length {:.0f} m)", c.how, diverge, lead, dcum.back());
            continue;
        }
        auto plan              = DetourPlan{};
        plan.detour.from_along = from_s;
        plan.detour.shape      = std::move(r.shape);
        plan.detour.speed_mps  = std::move(r.speed_mps);
        plan.detour.road_class = std::move(r.road_class);
        plan.detour.maneuvers  = std::move(r.maneuvers);
        plan.maneuver          = mi;
        plan.how               = c.how;
        plan.dist_ahead_m      = s_m - along_now;
        return plan;
    }

    // nothing usable from the router: drive straight on off the road
    auto plan              = DetourPlan{};
    plan.detour.from_along = from_s;
    plan.detour.shape      = {p_from, p_m};
    for(auto j = 1; j <= 20; j += 1) {
        plan.detour.shape.push_back(geo::offset(p_m, in_b, 20.0 * j));
    }
    plan.detour.speed_mps.assign(plan.detour.shape.size(), float(30 / 3.6));
    plan.maneuver     = mi;
    plan.how          = "synthetic";
    plan.dist_ahead_m = s_m - along_now;
    return plan;
}
