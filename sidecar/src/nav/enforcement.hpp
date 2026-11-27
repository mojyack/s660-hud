#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include "geo.hpp"

// Enforcement points (オービス, N システム, ネズミ捕り, ...) from the TSV made by
// scripts/orbis-tsv.py (`--enforcement PATH`, docs/enforcement.md). Not
// redistributable: the data never goes into git, tests use made-up points.
//
// Two ways of finding the point we are heading for:
//   - on a route: points within snap_m of the route, approached in the route's
//     direction, are matched once per route (route_hits); the distance is
//     measured along the route, so a parallel road or the other carriageway
//     never warns
//   - without a route (or off it), on the matched road (EnfRoad): the points
//     around are measured along the road from the matched position by the map
//     matcher, so only a point that the road we are on leads to warns (not
//     one on a parallel road, such as 東名 seen from 新東名)
//   - without a route and without a match: straight-line distance, the point
//     ahead of the vehicle's heading, inside its approach sector
enum class EnfKind : uint8_t {
    orbis   = 1, // fixed / semi-fixed camera
    nsystem = 2,
    tunnel  = 3,
    rat     = 4, // ネズミ捕り (past)
    check   = 5, // 検問 (past)
    mobile  = 6, // 移動式オービス (past)
};

struct EnfPoint {
    LatLon   pos;
    EnfKind  kind      = EnfKind::orbis;
    bool     highway   = false;
    uint16_t limit_kmh = 0; // 0 = unknown
    // approach sectors: the car is approaching when the bearing FROM the point
    // TO the car is within brg +- ang/2 (deg). -1 = no sector
    std::array<int16_t, 2> brg = {-1, -1};
    std::array<int16_t, 2> ang = {-1, -1};
};

// warned kinds (N システム / tunnel: map only)
inline auto enf_warns(const EnfKind k) -> bool {
    return k == EnfKind::orbis || k == EnfKind::rat || k == EnfKind::check || k == EnfKind::mobile;
}

// distance at which the warning (tile + first sound) starts
inline auto enf_start_m(const EnfPoint& p) -> double {
    if(p.kind == EnfKind::orbis) {
        return p.highway ? 2000.0 : 500.0;
    }
    return p.highway ? 1000.0 : 500.0;
}

// is `from_point_deg` (bearing from the point to the car) inside an approach
// sector? A point without sectors is approached from anywhere.
auto enf_sector_ok(const EnfPoint& p, double from_point_deg) -> bool;

struct EnfDb {
    static constexpr auto cell_deg = 0.05;

    std::vector<EnfPoint>                      points; // sorted by cell after build_index()
    std::vector<std::pair<uint32_t, uint32_t>> cells;  // (cell key, first point), sorted by key

    // read the TSV; false (and `err`) on failure
    auto load(const std::string& path, std::string& err) -> bool;
    // sort `points` into cells (load() does it; tests fill points directly)
    auto build_index() -> void;

    static auto cell_key(int iy, int ix) -> uint32_t {
        return uint32_t(iy + 2000) * 8000u + uint32_t(ix + 4000);
    }
    static auto cell_y(const double lat) -> int {
        return int(std::floor(lat / cell_deg));
    }
    static auto cell_x(const double lon) -> int {
        return int(std::floor(lon / cell_deg));
    }

    // f(index) for every point in the cells overlapping [lo, hi]
    template <class F>
    auto for_each_in(const LatLon lo, const LatLon hi, F&& f) const -> void {
        const auto x0 = cell_x(lo.lon), x1 = cell_x(hi.lon);
        for(auto iy = cell_y(lo.lat); iy <= cell_y(hi.lat); iy += 1) {
            const auto k0 = cell_key(iy, x0), k1 = cell_key(iy, x1);
            auto       it = std::lower_bound(cells.begin(), cells.end(), std::pair{k0, 0u});
            for(; it != cells.end() && it->first <= k1; ++it) {
                const auto end = it + 1 != cells.end() ? (it + 1)->second : uint32_t(points.size());
                for(auto i = it->second; i < end; i += 1) {
                    f(i);
                }
            }
        }
    }
    // around `c`, `r_m` metres each way
    template <class F>
    auto for_each_near(const LatLon c, const double r_m, F&& f) const -> void {
        const auto dlat = r_m / 111000.0;
        const auto dlon = r_m / (111000.0 * std::max(0.2, std::cos(c.lat * geo::deg2rad)));
        for_each_in({c.lat - dlat, c.lon - dlon}, {c.lat + dlat, c.lon + dlon}, f);
    }
};

// a point matched onto the route
struct EnfHit {
    double   along; // position along the route (m)
    uint32_t idx;   // into EnfDb::points
};

constexpr auto enf_snap_m = 30.0; // a point this close to the route is on it

// every point on the route (see above), sorted by `along`
auto enf_route_hits(const EnfDb& db, const std::vector<LatLon>& shape, const std::vector<double>& cum) -> std::vector<EnfHit>;

// free mode on the matched road: the caller passes `ask` to the map matcher
// (MatchTargets) and fills `known` from its newest result
struct EnfRoad {
    static constexpr size_t max = 8;
    struct Dist {
        uint32_t idx     = 0;
        double   road_m  = -1; // along the road from `at` (< 0: not reachable)
        double   bearing = 0;  // road direction at the point
    };
    // in: the newest match
    bool                  valid = false; // a match near the car: use the road (else straight lines)
    LatLon                at;            // the matched position the distances are from
    std::array<Dist, max> known;
    size_t                n_known = 0;
    // out: the points to measure, nearest first, and how far to search
    std::array<uint32_t, max> ask;
    size_t                    n_ask   = 0;
    double                    limit_m = 0;
};

// The warning state: which point the tile shows and when to sound.
struct EnfWarner {
    enum class Sound {
        none,
        first, // the warning starts
        over,  // passing 1 km / 500 m / 200 m over the limit
    };
    static constexpr std::array<double, 3> over_at_m  = {1000.0, 500.0, 200.0};
    static constexpr auto                  ahead_deg  = 25.0;  // free mode: the point is this close to our heading
    static constexpr auto                  keep_deg   = 90.0;  // ... and stays shown until it is this far off it
    static constexpr auto                  keep_m     = 200.0; // ... or this much farther than the start distance
    static constexpr auto                  road_ratio = 1.5;   // road mode: a point is asked when its road distance may be within the start distance

    // what the tile shows
    bool     active  = false;
    uint32_t idx     = 0;
    double   dist_m  = 0;
    double   start_m = 0;
    bool     over    = false; // over the limit (rounded km/h > limit)

    // points already warned (no second first-sound when switching modes or
    // when the free mode loses and finds a point again). Forgotten 3 km away.
    struct Seen {
        uint32_t idx        = UINT32_MAX;
        bool     first_done = false;
        size_t   stage      = 0; // next over_at_m entry
    };
    std::array<Seen, 8>   seen;
    size_t                seen_next = 0;
    uint32_t              last_idx  = UINT32_MAX; // the point shown last: one within merge_m of it takes over silently
    static constexpr auto merge_m   = 150.0;

    // on a route: `hits` from enf_route_hits, `along` our position on it
    auto update_route(const EnfDb& db, const std::vector<EnfHit>& hits, double along, LatLon pos, double speed_mps) -> Sound;
    // no route / off it: along the matched road when `road` is valid, else
    // straight-line distance, heading and sectors
    auto update_free(const EnfDb& db, LatLon pos, double heading_deg, double speed_mps, EnfRoad* road = nullptr) -> Sound;
    auto update_road(const EnfDb& db, LatLon pos, double heading_deg, double speed_mps, EnfRoad& road) -> Sound;
    auto reset() -> void {
        active = false;
    }

    auto seen_entry(uint32_t i) -> Seen&;
    auto forget_far(const EnfDb& db, LatLon pos) -> void;
    auto step(const EnfDb& db, bool found, uint32_t i, double dist, double speed_mps) -> Sound;
};
