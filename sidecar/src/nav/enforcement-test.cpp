// enforcement-point matching and warning logic, on made-up points (the real
// data must not go into git). Run: meson test -C build enforcement
#include <cstdio>
#include <cstdlib>

#include "enforcement.hpp"

namespace {
auto failures = 0;

auto check(const bool ok, const char* what) -> void {
    if(!ok) {
        std::printf("FAIL: %s\n", what);
        failures += 1;
    }
}

using Sound = EnfWarner::Sound;

// a straight route due north from (35.0, 139.0), ~10.5 km; positions are
// given by the distance along it (geo::offset's flat-earth metres differ from
// the route's great-circle ones by ~0.7 %)
std::vector<LatLon> shape;
std::vector<double> cum;

auto north(const double m) -> LatLon {
    return geo::point_at(shape, cum, m);
}

auto point(const LatLon pos, const EnfKind kind, const bool hw, const int limit, const int brg, const int ang) -> EnfPoint {
    auto p   = EnfPoint{pos, kind, hw, uint16_t(limit)};
    p.brg[0] = int16_t(brg);
    p.ang[0] = int16_t(ang);
    return p;
}
} // namespace

auto main() -> int {
    for(auto i = 0; i <= 105; i += 1) {
        shape.push_back(LatLon{35.0 + i * 0.0009, 139.0});
    }
    cum = geo::cumulative_lengths(shape);

    auto db = EnfDb();
    // 0: orbis at 5 km, approached from the south (the car is south of it: bearing 180 from the point)
    db.points.push_back(point(north(5000), EnfKind::orbis, true, 100, 180, 60));
    // 1: same place, for the other direction only: not on our way
    db.points.push_back(point(north(5000), EnfKind::orbis, true, 100, 0, 60));
    // 2: 60 m east of the route at 7 km (a parallel road): not on the route
    db.points.push_back(point(geo::offset(north(7000), 90, 60), EnfKind::orbis, true, 100, 180, 60));
    // 3: N system at 8 km: on the route but never warned
    db.points.push_back(point(north(8000), EnfKind::nsystem, true, 0, 180, 60));
    // 4: past ネズミ捕り 10 m off the route at 9 km, no sector
    db.points.push_back(point(geo::offset(north(9000), 270, 10), EnfKind::rat, true, 80, -1, -1));
    db.build_index();

    // --- matching onto the route ---
    const auto hits  = enf_route_hits(db, shape, cum);
    auto       kinds = std::vector<EnfKind>();
    for(const auto& h : hits) {
        kinds.push_back(db.points[h.idx].kind);
    }
    check(hits.size() == 3, "three points on the route (orbis, N, rat)");
    if(hits.size() == 3) {
        check(kinds[0] == EnfKind::orbis && std::abs(hits[0].along - 5000) < 1, "orbis at 5000 m along");
        check(kinds[1] == EnfKind::nsystem && std::abs(hits[1].along - 8000) < 1, "N at 8000 m");
        check(kinds[2] == EnfKind::rat && std::abs(hits[2].along - 9000) < 1, "rat at 9000 m");
        check(db.points[hits[0].idx].brg[0] == 180, "the orbis for our direction");
    }

    // --- warning along the route, over the limit (110 km/h at 100) ---
    {
        auto w      = EnfWarner();
        auto sounds = std::vector<std::pair<double, Sound>>();
        for(auto a = 0.0; a <= 9500.0; a += 10.0) {
            const auto s = w.update_route(db, hits, a, north(a), 110 / 3.6);
            if(s != Sound::none) {
                sounds.push_back({5000 - a, s});
            }
            if(a == 4000.0) {
                check(w.active && std::abs(w.dist_m - 1000) < 1 && w.over, "tile at 1 km, over");
            }
            if(a == 2000.0) {
                check(!w.active, "no tile 3 km before");
            }
            if(a == 6000.0) {
                check(!w.active, "no tile between the orbis and the rat (N is not warned)");
            }
        }
        // orbis: first at 2 km, over at 1 km / 500 m / 200 m; rat: first at 1 km before it (4000 m past the orbis)
        check(sounds.size() == 5, "five sounds");
        if(sounds.size() == 5) {
            check(sounds[0].second == Sound::first && std::abs(sounds[0].first - 2000) < 1, "first at 2 km");
            check(sounds[1].second == Sound::over && std::abs(sounds[1].first - 1000) < 1, "over at 1 km");
            check(sounds[2].second == Sound::over && std::abs(sounds[2].first - 500) < 1, "over at 500 m");
            check(sounds[3].second == Sound::over && std::abs(sounds[3].first - 200) < 1, "over at 200 m");
            check(sounds[4].second == Sound::first && std::abs(sounds[4].first + 3000) <= 10, "rat: once at 1 km (10 m steps)");
        }
    }
    // --- within the limit: the first sound only ---
    {
        auto w = EnfWarner();
        auto n = 0;
        for(auto a = 0.0; a <= 5100.0; a += 10.0) {
            n += w.update_route(db, hits, a, north(a), 95 / 3.6) != Sound::none;
        }
        check(n == 1 && !w.active, "within the limit: one sound, gone after the point");
    }

    // --- two points 50 m apart: one sound ---
    {
        auto db2 = EnfDb();
        db2.points.push_back(point(north(3000), EnfKind::rat, false, 40, -1, -1));
        db2.points.push_back(point(north(3050), EnfKind::rat, false, 40, -1, -1));
        db2.build_index();
        const auto h2 = enf_route_hits(db2, shape, cum);
        auto       w  = EnfWarner();
        auto       n  = 0;
        auto       on = 0;
        for(auto a = 0.0; a <= 4000.0; a += 10.0) {
            n += w.update_route(db2, h2, a, north(a), 50 / 3.6) != Sound::none;
            on += w.active;
        }
        check(h2.size() == 2 && n == 1, "a cluster sounds once");
        check(on > 50, "... and is shown until the last of it");
    }

    // --- no route: straight line, heading, sector ---
    {
        auto w = EnfWarner();
        auto s = w.update_free(db, north(3500), 0, 110 / 3.6); // heading north, 1.5 km before the orbis
        check(s == Sound::first && w.active && db.points[w.idx].brg[0] == 180, "free: the orbis ahead");
        check(std::abs(w.dist_m - 1500) < 2, "free: straight-line distance");
        s = w.update_free(db, north(4100), 0, 110 / 3.6);
        check(s == Sound::over, "free: over at 1 km");
        s = w.update_free(db, north(5050), 0, 110 / 3.6);
        // (the parallel road's orbis 2 km on is ahead now: free mode cannot tell roads apart)
        check(!w.active || w.dist_m > 1500, "free: gone after passing");

        auto w2 = EnfWarner();
        w2.update_free(db, north(6500), 180, 110 / 3.6); // southbound, 1.5 km north of the orbis
        check(w2.active && db.points[w2.idx].brg[0] == 0, "free southbound: the other direction's orbis");
        auto w3 = EnfWarner();
        w3.update_free(db, north(3500), 90, 110 / 3.6); // heading east: not ahead
        check(!w3.active, "free: a point not ahead is not warned");
    }

    // --- no route, on the matched road: the matcher's road distances decide ---
    {
        // a stand-in for the matcher: points on our road (x = 139.0) at their
        // distance north, those behind and the parallel road's (2) not reachable
        // (build_index() reordered the points: tell them by place)
        const auto par     = [&](const uint32_t k) { return db.points[k].pos.lon > 139.0003; };
        const auto ours    = [&](const uint32_t k) { return db.points[k].kind == EnfKind::orbis && !par(k) && db.points[k].brg[0] == 180; };
        const auto measure = [&](EnfRoad& r, const double at) {
            r.valid   = true;
            r.at      = north(at);
            r.n_known = r.n_ask;
            for(auto i = size_t(0); i < r.n_ask; i += 1) {
                const auto k = r.ask[i];
                const auto d = par(k) || db.points[k].pos.lat < north(at).lat ? -1.0 : geo::distance_m(north(at), db.points[k].pos);
                r.known[i]   = {k, d, 0.0}; // the road runs north
            }
        };
        auto w  = EnfWarner();
        auto r  = EnfRoad();
        r.valid = true;
        r.at    = north(3500);
        auto s  = w.update_free(db, north(3500), 0, 110 / 3.6, &r);
        check(s == Sound::none && !w.active, "road: nothing before the distances are known");
        auto asked = false;
        for(auto i = size_t(0); i < r.n_ask; i += 1) {
            asked = asked || ours(r.ask[i]);
        }
        check(asked && r.limit_m >= 1500, "road: the orbis ahead is asked");
        measure(r, 3500);
        s = w.update_free(db, north(3510), 0, 110 / 3.6, &r);
        check(s == Sound::first && w.active && ours(w.idx), "road: the orbis on our road");
        check(std::abs(w.dist_m - 1490) < 3, "road: the road distance, less the move since");
        // past it: the parallel road's orbis (2 km on, ahead, in its sector) must not warn
        auto parallel = false;
        for(auto a = 5100.0; a <= 6900.0; a += 10.0) {
            measure(r, a - 10);
            w.update_free(db, north(a), 0, 110 / 3.6, &r);
            parallel = parallel || (w.active && par(w.idx));
        }
        check(!parallel, "road: the parallel road's orbis is not warned");
        // the same with straight lines warns about it
        auto ws = EnfWarner();
        ws.update_free(db, north(5500), 0, 110 / 3.6);
        check(ws.active && par(ws.idx), "free (no match): the parallel road's orbis warns");
        // the road in the other direction: the orbis for our direction is not approached in its sector
        auto w2     = EnfWarner();
        auto r2     = EnfRoad();
        r2.valid    = true;
        r2.at       = north(3500);
        r2.n_known  = 2;
        auto ours_i = uint32_t(0), other_i = uint32_t(0);
        for(auto k = uint32_t(0); k < db.points.size(); k += 1) {
            ours_i  = ours(k) ? k : ours_i;
            other_i = db.points[k].kind == EnfKind::orbis && db.points[k].brg[0] == 0 ? k : other_i;
        }
        r2.known[0] = {ours_i, 1500.0, 180.0}; // reached driving south past it (a loop)
        r2.known[1] = {other_i, 1500.0, 0.0};  // northbound: outside its sector (it is for southbound cars)
        w2.update_free(db, north(3500), 0, 110 / 3.6, &r2);
        check(!w2.active, "road: a point approached outside its sector is not warned");
    }

    if(failures == 0) {
        std::printf("ok\n");
    }
    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
