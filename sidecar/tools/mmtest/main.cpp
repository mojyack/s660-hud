// Replays a trace through the online map matcher (src/nav/valhalla-matcher.cpp).
//   mmtest VALHALLA_JSON TRACE_JSON [ACCURACY_M] [--expect T0 T1 NAME]...
//   mmtest VALHALLA_JSON --sim LAT,LON LAT,LON NOISE_M SEEDS [MAX_OFF_PCT]
// TRACE_JSON: {"shape":[{"lat","lon","time"},...]} (a trace_attributes request,
// e.g. var/drives/drive-1125-1219/route-recon/req.json). Heading and speed come
// from consecutive points unless the points carry "heading", "speed", "accuracy". Prints one line per point and a summary; each
// --expect requires every match with T0 <= time <= T1 to be on a road named NAME
// (exit status 1 otherwise).
// --sim: drives the Valhalla route between the two points (speed limits, 20 km/h
// at turns, a fix every 0.5 s) with the GNSS error of DummyGnss (NAV_GNSS_NOISE:
// a bias wandering with sigma NOISE_M, 30 s) for seeds 1..SEEDS, and counts the
// matches more than 10 m from the route (on another road). Exit status 1 if any
// seed has more than MAX_OFF_PCT (default 2) % of them, or 3 s of them in a row
// (RouteTracker's reroute).
//   mmtest VALHALLA_JSON --enf TSV LAT,LON LAT,LON [NOISE_M]
// --enf: drives the route as --sim (one seed) without guidance and warns about
// the enforcement points of TSV (docs/enforcement.md) in free mode, on the
// matched road (EnfRoad) and with straight lines, and compares both with the
// points on the route (enf_route_hits, which the route mode uses). Prints the
// warnings; exit status 1 if the road mode misses a point on the route or
// warns about one that is not on it.
#include <chrono>
#include <fstream>
#include <print>
#include <random>

#include <nlohmann/json.hpp>

#include "../../src/nav/enforcement.hpp"
#include "../../src/nav/map-matcher.hpp"
#include "../../src/nav/valhalla-router.hpp"

namespace {
auto parse_ll(const std::string& s) -> LatLon {
    const auto c = s.find(',');
    return {std::stod(s.substr(0, c)), std::stod(s.substr(c + 1))};
}

auto sim(const char* const config, const LatLon from, const LatLon to, const double noise, const int seeds, const double max_off_pct) -> int {
    auto       router = ValhallaRouter(config);
    const auto route  = router.solve(RouteRequest{.from = from, .to = to});
    if(!route.error.empty()) {
        std::println(stderr, "{}", route.error);
        return 1;
    }
    const auto& shape = route.shape;
    const auto  cum   = geo::cumulative_lengths(shape);
    const auto  total = cum.back();
    auto        turns = std::vector<double>(); // along of turning maneuvers
    for(const auto& m : route.maneuvers) {
        if(m.dir != TurnDir::straight && m.dir != TurnDir::none) {
            turns.push_back(cum[std::min(m.shape_index, shape.size() - 1)]);
        }
    }
    // distance from the route near `s` (a route passing the same place again later does not count)
    const auto off_route = [&](const LatLon p, const double s) {
        auto best = 1e9;
        for(auto i = size_t(1); i < shape.size(); i += 1) {
            if(cum[i] >= s - 200 && cum[i - 1] <= s + 200) {
                best = std::min(best, geo::segment_distance_m(p, shape[i - 1], shape[i]));
            }
        }
        return best;
    };
    std::println("route {:.1f} km, {} points, {} turns", total / 1000, shape.size(), turns.size());
    auto ok = true;
    for(auto seed = 1; seed <= seeds; seed += 1) {
        const auto     m   = std::unique_ptr<Matcher>(sidecar_valhalla_matcher(config));
        auto           rng = std::mt19937(seed);
        auto           g   = std::normal_distribution(0.0, 1.0);
        auto           be = 0.0, bn = 0.0, s = 0.0, t = 0.0;
        auto           n = 0, off = 0;
        auto           streak = 0.0, worst = 0.0, worst_at = 0.0;
        constexpr auto dt = 0.5;
        while(s < total) {
            auto v = 16.7;
            for(auto i = size_t(1); i < shape.size(); i += 1) {
                if(cum[i] > s) {
                    v = std::min(v, double(route.speed_mps[i - 1]));
                    break;
                }
            }
            for(const auto ts : turns) {
                if(std::abs(ts - s) < 20) {
                    v = 5.6;
                }
            }
            s += v * dt;
            t += dt;
            const auto a  = std::exp(-dt / 30.0);
            const auto w  = noise * std::sqrt(1 - a * a);
            be            = be * a + w * g(rng);
            bn            = bn * a + w * g(rng);
            const auto p  = geo::point_at(shape, cum, std::min(s, total));
            auto       fx = Fix{.time = t, .pos = p, .heading = geo::bearing_deg(geo::point_at(shape, cum, std::max(0.0, s - 4)), geo::point_at(shape, cum, std::min(total, s + 4))), .speed = v, .accuracy = noise, .valid = true};
            fx.pos.lat += bn / 110540.0;
            fx.pos.lon += be / (111320.0 * std::cos(fx.pos.lat * geo::deg2rad));
            const auto r = m->match(fx);
            n += 1;
            if(!r.valid || off_route(r.pos, s) > 10) {
                off += 1;
                streak += dt;
                if(streak > worst) {
                    worst    = streak;
                    worst_at = s;
                }
            } else {
                streak = 0;
            }
        }
        const auto pct = 100.0 * off / n;
        std::println("seed {}: {:.1f}% off the route ({}/{}), longest {:.1f} s at {:.0f} m, {} breaks", seed, pct, off, n, worst, worst_at,
                     m->match(Fix{}).breaks);
        ok = ok && pct <= max_off_pct && worst < 3;
    }
    return ok ? 0 : 1;
}
auto enf(const char* const config, const char* const tsv, const LatLon from, const LatLon to, const double noise) -> int {
    auto db  = EnfDb();
    auto err = std::string();
    if(!db.load(tsv, err)) {
        std::println(stderr, "{}", err);
        return 1;
    }
    auto       router = ValhallaRouter(config);
    const auto route  = router.solve(RouteRequest{.from = from, .to = to});
    if(!route.error.empty()) {
        std::println(stderr, "{}", route.error);
        return 1;
    }
    const auto& shape = route.shape;
    const auto  cum   = geo::cumulative_lengths(shape);
    const auto  total = cum.back();
    const auto  hits  = enf_route_hits(db, shape, cum);
    auto        truth = std::vector<uint32_t>(); // warned points on the route
    for(const auto& h : hits) {
        if(enf_warns(db.points[h.idx].kind)) {
            truth.push_back(h.idx);
        }
    }
    std::println("route {:.1f} km, {} warned points on it", total / 1000, truth.size());
    for(const auto& h : hits) {
        if(enf_warns(db.points[h.idx].kind)) {
            std::println("  on route: #{} kind {} at {:.0f} m ({:.6f},{:.6f})", h.idx, int(db.points[h.idx].kind), h.along, db.points[h.idx].pos.lat, db.points[h.idx].pos.lon);
        }
    }
    auto turns = std::vector<double>();
    for(const auto& m : route.maneuvers) {
        if(m.dir != TurnDir::straight && m.dir != TurnDir::none) {
            turns.push_back(cum[std::min(m.shape_index, shape.size() - 1)]);
        }
    }
    const auto m = std::unique_ptr<Matcher>(sidecar_valhalla_matcher(config));
    if(m == nullptr) {
        return 1;
    }
    auto           rng = std::mt19937(1);
    auto           g   = std::normal_distribution(0.0, 1.0);
    auto           be = 0.0, bn = 0.0, s = 0.0, t = 0.0;
    auto           wroad = EnfWarner(), wfree = EnfWarner();
    auto           road        = EnfRoad();
    auto           tg          = MatchTargets();
    auto           warned_road = std::vector<uint32_t>(), warned_free = std::vector<uint32_t>();
    auto           max_ms = 0.0, sum_ms = 0.0;
    auto           n_meas = 0;
    constexpr auto dt     = 0.1;
    const auto     note   = [&](const char* const mode, const EnfWarner& w, std::vector<uint32_t>& out) {
        if(!w.active || std::ranges::find(out, w.idx) != out.end()) {
            return;
        }
        out.push_back(w.idx);
        const auto  on = std::ranges::find(truth, w.idx) != truth.end();
        const auto& p  = db.points[w.idx];
        std::println("{:7.1f} s {:6.0f} m {}: #{} kind {} at {:.6f},{:.6f} dist {:.0f} m {}", t, s, mode, w.idx, int(p.kind), p.pos.lat, p.pos.lon, w.dist_m, on ? "(on the route)" : "(NOT on the route)");
        if(!on) {
            auto best = 1e18, best_along = 0.0;
            for(auto i = size_t(1); i < shape.size(); i += 1) {
                auto       f = 0.0;
                const auto d = geo::segment_distance_m(p.pos, shape[i - 1], shape[i], &f);
                if(d < best) {
                    best       = d;
                    best_along = cum[i - 1] + (cum[i] - cum[i - 1]) * f;
                }
            }
            std::println("          {:.0f} m from the route at {:.0f} m along", best, best_along);
        }
    };
    while(s < total) {
        auto v = 16.7;
        for(auto i = size_t(1); i < shape.size(); i += 1) {
            if(cum[i] > s) {
                v = std::min(v, double(route.speed_mps[i - 1]));
                break;
            }
        }
        for(const auto ts : turns) {
            if(std::abs(ts - s) < 20) {
                v = 5.6;
            }
        }
        s += v * dt;
        t += dt;
        const auto a = std::exp(-dt / 30.0);
        const auto w = noise * std::sqrt(1 - a * a);
        be           = be * a + w * g(rng);
        bn           = bn * a + w * g(rng);
        auto fx      = Fix{.time = t, .pos = geo::point_at(shape, cum, std::min(s, total)), .heading = geo::bearing_deg(geo::point_at(shape, cum, std::max(0.0, s - 4)), geo::point_at(shape, cum, std::min(total, s + 4))), .speed = v, .accuracy = std::max(noise, 5.0), .valid = true};
        fx.pos.lat += bn / 110540.0;
        fx.pos.lon += be / (111320.0 * std::cos(fx.pos.lat * geo::deg2rad));
        // as NavScreen: post last frame's asks, take the result
        tg.n       = 0;
        tg.limit_m = road.limit_m;
        for(auto i = size_t(0); i < road.n_ask; i += 1) {
            tg.v[i] = {road.ask[i], db.points[road.ask[i]].pos};
            tg.n    = i + 1;
        }
        const auto t0 = std::chrono::steady_clock::now();
        const auto r  = m->match(fx, tg);
        const auto ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        if(r.time == t && tg.n > 0) {
            max_ms = std::max(max_ms, ms);
            sum_ms += ms;
            n_meas += 1;
        }
        road.valid   = r.valid && r.dist_m <= 60;
        road.at      = r.pos;
        road.n_known = r.valid ? r.n_targets : 0;
        for(auto i = size_t(0); i < road.n_known; i += 1) {
            road.known[i] = {r.targets[i].id, r.targets[i].road_m, r.targets[i].bearing};
        }
        // the car is drawn on the matched road
        const auto pos = road.valid ? LatLon{fx.pos.lat + (r.pos.lat - r.fix_pos.lat), fx.pos.lon + (r.pos.lon - r.fix_pos.lon)} : fx.pos;
        wroad.update_free(db, pos, fx.heading, fx.speed, &road);
        wfree.update_free(db, pos, fx.heading, fx.speed);
        note("road", wroad, warned_road);
        note("free", wfree, warned_free);
    }
    auto bad = 0;
    for(const auto k : truth) {
        if(std::ranges::find(warned_road, k) == warned_road.end()) {
            std::println("road mode missed #{}", k);
            bad += 1;
        }
    }
    for(const auto k : warned_road) {
        bad += std::ranges::find(truth, k) == truth.end();
    }
    auto extra_free = 0;
    for(const auto k : warned_free) {
        extra_free += std::ranges::find(truth, k) == truth.end();
    }
    std::println("road: {} warned ({} not on the route), free: {} warned ({} not on the route); measuring avg {:.2f} ms, max {:.2f} ms ({} times)", warned_road.size(), bad, warned_free.size(), extra_free,
                 n_meas > 0 ? sum_ms / n_meas : 0, max_ms, n_meas);
    return bad == 0 ? 0 : 1;
}
} // namespace

auto main(const int argc, const char* const* argv) -> int {
    if(argc >= 7 && std::string_view(argv[2]) == "--sim") {
        return sim(argv[1], parse_ll(argv[3]), parse_ll(argv[4]), std::stod(argv[5]), std::stoi(argv[6]), argc > 7 ? std::stod(argv[7]) : 2.0);
    }
    if(argc >= 6 && std::string_view(argv[2]) == "--enf") {
        return enf(argv[1], argv[3], parse_ll(argv[4]), parse_ll(argv[5]), argc > 6 ? std::stod(argv[6]) : 0.0);
    }
    if(argc < 3) {
        std::println(stderr, "usage: {} VALHALLA_JSON TRACE_JSON [ACCURACY_M] [--expect T0 T1 NAME]...", argv[0]);
        return 2;
    }
    struct Expect {
        double      t0, t1;
        std::string name;
        int         bad = 0, n = 0;
    };
    auto accuracy = 30.0;
    auto expects  = std::vector<Expect>();
    for(auto i = 3; i < argc; i += 1) {
        if(std::string_view(argv[i]) == "--expect" && i + 3 < argc) {
            expects.push_back({std::stod(argv[i + 1]), std::stod(argv[i + 2]), argv[i + 3]});
            i += 3;
        } else {
            accuracy = std::stod(argv[i]);
        }
    }
    const auto m = std::unique_ptr<Matcher>(sidecar_valhalla_matcher(argv[1]));
    if(m == nullptr) {
        return 1;
    }
    const auto shape = nlohmann::json::parse(std::ifstream(argv[2]))["shape"];
    auto       pts   = std::vector<Fix>();
    for(const auto& p : shape) {
        pts.push_back(Fix{.time = p["time"], .pos = {p["lat"], p["lon"]}, .heading = p.value("heading", -1.0), .speed = p.value("speed", -1.0), .accuracy = p.value("accuracy", accuracy), .valid = true});
    }
    for(auto i = size_t(0); i < pts.size(); i += 1) {
        if(pts[i].speed >= 0) {
            continue; // given (an app log: "matcher: fix" lines at NAV_LOGLEVEL=debug)
        }
        const auto a = i > 0 ? i - 1 : 0;
        const auto b = std::min(pts.size() - 1, i + 1);
        const auto d = geo::distance_m(pts[a].pos, pts[b].pos);
        const auto t = pts[b].time - pts[a].time;
        pts[i].speed = t > 0 ? d / t : 0;
        if(d > 1) {
            pts[i].heading = geo::bearing_deg(pts[a].pos, pts[b].pos);
        }
    }

    auto       sum_d = 0.0, max_d = 0.0;
    auto       n = 0, switches = 0;
    auto       last_way = uint64_t(0);
    const auto t0       = std::chrono::steady_clock::now();
    for(const auto& f : pts) {
        const auto r = m->match(f);
        std::println("{:7.1f} {:.6f},{:.6f} {:3.0f}km/h -> {} {:5.1f}m b{} way {} class {} {}km/h {}", f.time, f.pos.lat, f.pos.lon, f.speed * 3.6,
                     r.valid ? "ok" : "--", r.dist_m, r.breaks, r.way_id, r.road_class, r.speed_kmh, r.name);
        if(!r.valid) {
            continue;
        }
        n += 1;
        sum_d += r.dist_m;
        max_d = std::max(max_d, r.dist_m);
        switches += last_way != 0 && r.way_id != last_way;
        last_way = r.way_id;
        for(auto& e : expects) {
            if(f.time >= e.t0 && f.time <= e.t1) {
                e.n += 1;
                e.bad += r.name != e.name;
            }
        }
    }
    const auto dt = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    std::println("matched {}/{} points, mean {:.1f} m, max {:.1f} m, {} way changes, {} breaks, {:.2f} ms/point", n, pts.size(), n > 0 ? sum_d / n : 0, max_d,
                 switches, m->match(Fix{}).breaks, dt * 1000 / double(pts.size()));
    auto ok = true;
    for(const auto& e : expects) {
        std::println("expect {} in {:.0f}..{:.0f} s: {}/{} off", e.name, e.t0, e.t1, e.bad, e.n);
        ok = ok && e.bad == 0 && e.n > 0;
    }
    return ok ? 0 : 1;
}
