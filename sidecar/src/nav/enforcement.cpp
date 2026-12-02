#include "enforcement.hpp"

#include <charconv>
#include <format>
#include <fstream>
#include <string_view>

auto enf_sector_ok(const EnfPoint& p, const double from_point_deg) -> bool {
    auto any = false;
    for(auto k = 0; k < 2; k += 1) {
        if(p.brg[k] < 0 || p.ang[k] < 0) {
            continue;
        }
        any = true;
        if(std::abs(geo::angle_diff_deg(p.brg[k], from_point_deg)) <= p.ang[k] / 2.0) {
            return true;
        }
    }
    return !any;
}

namespace {
template <class T>
auto parse(const std::string_view s, T& out) -> bool {
    const auto r = std::from_chars(s.data(), s.data() + s.size(), out);
    return r.ec == std::errc() && r.ptr == s.data() + s.size();
}
} // namespace

auto EnfDb::load(const std::string& path, std::string& err) -> bool {
    auto in = std::ifstream(path);
    if(!in) {
        err = "cannot open " + path;
        return false;
    }
    // columns (scripts/orbis-tsv.py): key type lat lon road limit system camera lane_type lane_side
    // lane_num tunnel bearing1 angle1 icon1 bearing2 angle2 icon2 [details of the cameras]
    enum { c_type = 1,
           c_lat,
           c_lon,
           c_road,
           c_limit,
           c_brg1 = 12,
           c_ang1,
           c_brg2 = 15,
           c_ang2,
           c_min,
    };
    auto line = std::string();
    auto f    = std::array<std::string_view, c_min>();
    auto row  = 0;
    points.clear();
    while(std::getline(in, line)) {
        row += 1;
        if(row == 1) {
            continue; // header
        }
        auto n = 0;
        auto b = size_t(0);
        while(n < c_min) {
            const auto e   = line.find('\t', b);
            f[size_t(n++)] = std::string_view(line).substr(b, e == std::string::npos ? std::string::npos : e - b);
            if(e == std::string::npos) {
                break;
            }
            b = e + 1;
        }
        if(n < c_min) {
            err = std::format("{}:{}: {} columns, expected >= {}", path, row, n, int(c_min));
            return false;
        }
        auto p    = EnfPoint();
        auto type = 0, road = 0, limit = 0, b1 = 0, a1 = 0, b2 = 0, a2 = 0;
        if(!parse(f[c_type], type) || !parse(f[c_lat], p.pos.lat) || !parse(f[c_lon], p.pos.lon) || !parse(f[c_road], road) ||
           !parse(f[c_limit], limit) || !parse(f[c_brg1], b1) || !parse(f[c_ang1], a1) || !parse(f[c_brg2], b2) || !parse(f[c_ang2], a2) ||
           type < 1 || type > 6) {
            err = std::format("{}:{}: bad value", path, row);
            return false;
        }
        p.kind      = EnfKind(type);
        p.highway   = road == 2;
        p.limit_kmh = uint16_t(std::clamp(limit, 0, 300));
        p.brg       = {int16_t(b1), int16_t(b2)};
        p.ang       = {int16_t(a1), int16_t(a2)};
        points.push_back(p);
    }
    build_index();
    return true;
}

auto EnfDb::build_index() -> void {
    const auto key = [](const EnfPoint& p) { return cell_key(cell_y(p.pos.lat), cell_x(p.pos.lon)); };
    std::stable_sort(points.begin(), points.end(), [&](const EnfPoint& a, const EnfPoint& b) { return key(a) < key(b); });
    cells.clear();
    for(auto i = size_t(0); i < points.size(); i += 1) {
        const auto k = key(points[i]);
        if(cells.empty() || cells.back().first != k) {
            cells.push_back({k, uint32_t(i)});
        }
    }
}

auto enf_route_hits(const EnfDb& db, const std::vector<LatLon>& shape, const std::vector<double>& cum) -> std::vector<EnfHit> {
    struct Cand {
        uint32_t idx;
        double   along, d;
    };
    auto cands = std::vector<Cand>();
    for(auto i = size_t(1); i < shape.size() && i < cum.size(); i += 1) {
        const auto a = shape[i - 1], b = shape[i];
        if(cum[i] - cum[i - 1] < 0.1) {
            continue;
        }
        const auto dlat = enf_snap_m / 111000.0;
        const auto dlon = enf_snap_m / (111000.0 * std::max(0.2, std::cos(a.lat * geo::deg2rad)));
        const auto lo   = LatLon{std::min(a.lat, b.lat) - dlat, std::min(a.lon, b.lon) - dlon};
        const auto hi   = LatLon{std::max(a.lat, b.lat) + dlat, std::max(a.lon, b.lon) + dlon};
        // the car comes along the route, so it is seen from the point opposite to the segment's direction
        const auto from = std::fmod(geo::bearing_deg(a, b) + 180.0, 360.0);
        db.for_each_in(lo, hi, [&](const uint32_t k) {
            const auto& p = db.points[k];
            if(p.pos.lat < lo.lat || p.pos.lat > hi.lat || p.pos.lon < lo.lon || p.pos.lon > hi.lon) {
                return;
            }
            auto       t = 0.0;
            const auto d = geo::segment_distance_m(p.pos, a, b, &t);
            if(d <= enf_snap_m && enf_sector_ok(p, from)) {
                cands.push_back({k, cum[i - 1] + (cum[i] - cum[i - 1]) * t, d});
            }
        });
    }
    // one hit per pass of the route by the point (the closest segment); a
    // route that comes by again later (> 200 m on) gets another
    std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) { return a.idx != b.idx ? a.idx < b.idx : a.along < b.along; });
    auto hits = std::vector<EnfHit>();
    for(auto i = size_t(0); i < cands.size();) {
        auto best = i;
        auto j    = i + 1;
        for(; j < cands.size() && cands[j].idx == cands[i].idx && cands[j].along - cands[j - 1].along < 200.0; j += 1) {
            if(cands[j].d < cands[best].d) {
                best = j;
            }
        }
        hits.push_back({cands[best].along, cands[best].idx});
        i = j;
    }
    std::sort(hits.begin(), hits.end(), [](const EnfHit& a, const EnfHit& b) { return a.along < b.along; });
    return hits;
}

auto EnfWarner::seen_entry(const uint32_t i) -> Seen& {
    for(auto& s : seen) {
        if(s.idx == i) {
            return s;
        }
    }
    auto& s   = seen[seen_next];
    seen_next = (seen_next + 1) % seen.size();
    s         = Seen{i};
    return s;
}

auto EnfWarner::forget_far(const EnfDb& db, const LatLon pos) -> void {
    for(auto& s : seen) {
        if(s.idx < db.points.size() && geo::distance_m(pos, db.points[s.idx].pos) > 3000.0) {
            s = Seen{};
        }
    }
}

auto EnfWarner::step(const EnfDb& db, const bool found, const uint32_t i, const double dist, const double speed_mps) -> Sound {
    if(!found) {
        active = false;
        return Sound::none;
    }
    const auto& p = db.points[i];
    active        = true;
    idx           = i;
    dist_m        = std::max(0.0, dist);
    start_m       = enf_start_m(p);
    over          = p.limit_kmh > 0 && std::round(speed_mps * 3.6) > p.limit_kmh;

    auto& s   = seen_entry(i);
    auto  snd = Sound::none;
    if(!s.first_done) {
        s.first_done = true;
        // a cluster of points (the same place, entered twice) sounds once
        const auto near_last = last_idx < db.points.size() && last_idx != i && geo::distance_m(db.points[last_idx].pos, p.pos) < merge_m;
        snd                  = near_last ? Sound::none : Sound::first;
        // the repeats start below the first warning, and never for a past
        // (mobile) place: those sound once
        s.stage = p.kind == EnfKind::orbis ? 0 : over_at_m.size();
        while(s.stage < over_at_m.size() && (over_at_m[s.stage] >= start_m - 1 || dist <= over_at_m[s.stage])) {
            s.stage += 1;
        }
    }
    while(s.stage < over_at_m.size() && dist <= over_at_m[s.stage]) {
        if(over && snd == Sound::none) {
            snd = Sound::over;
        }
        s.stage += 1;
    }
    last_idx = i;
    return snd;
}

auto EnfWarner::update_route(const EnfDb& db, const std::vector<EnfHit>& hits, const double along, const LatLon pos, const double speed_mps) -> Sound {
    forget_far(db, pos);
    // the nearest warned point not yet passed (shown down to 5 m past it)
    auto it = std::lower_bound(hits.begin(), hits.end(), along - 5.0, [](const EnfHit& h, const double a) { return h.along < a; });
    for(; it != hits.end(); ++it) {
        const auto& p = db.points[it->idx];
        if(!enf_warns(p.kind)) {
            continue;
        }
        const auto d = it->along - along;
        if(d <= enf_start_m(p)) {
            return step(db, true, it->idx, d, speed_mps);
        }
        break;
    }
    return step(db, false, 0, 0, speed_mps);
}

auto EnfWarner::update_free(const EnfDb& db, const LatLon pos, const double heading_deg, const double speed_mps, EnfRoad* const road) -> Sound {
    forget_far(db, pos);
    if(road != nullptr && !road->valid) {
        road->n_ask = 0;
    }
    if(speed_mps < 2.0) {
        // stopped: the heading means nothing; keep what is shown
        if(active) {
            dist_m = std::max(0.0, geo::distance_m(pos, db.points[idx].pos));
        }
        return Sound::none;
    }
    if(road != nullptr && road->valid) {
        return update_road(db, pos, heading_deg, speed_mps, *road);
    }
    auto found  = false;
    auto best   = uint32_t(0);
    auto best_d = 1e18;
    db.for_each_near(pos, 2000.0 + keep_m, [&](const uint32_t k) {
        const auto& p = db.points[k];
        if(!enf_warns(p.kind)) {
            return;
        }
        const auto cur = active && idx == k; // the shown point stays a while longer
        const auto d   = geo::distance_m(pos, p.pos);
        if(d > enf_start_m(p) + (cur ? keep_m : 0.0) || d >= best_d) {
            return;
        }
        if(std::abs(geo::angle_diff_deg(heading_deg, geo::bearing_deg(pos, p.pos))) > (cur ? keep_deg : ahead_deg)) {
            return;
        }
        if(!enf_sector_ok(p, geo::bearing_deg(p.pos, pos))) {
            return;
        }
        found  = true;
        best   = k;
        best_d = d;
    });
    return step(db, found, best, best_d, speed_mps);
}

// free mode on the matched road: ask for the warned points around that are not
// behind us and whose road distance may be within their start distance, and
// warn about the nearest one the road leads to, approached inside its sector
auto EnfWarner::update_road(const EnfDb& db, const LatLon pos, const double heading_deg, const double speed_mps, EnfRoad& road) -> Sound {
    // the car has moved on since the distances were measured
    const auto moved = geo::distance_m(road.at, pos);

    auto found  = false;
    auto best   = uint32_t(0);
    auto best_d = 1e18;
    for(auto i = size_t(0); i < road.n_known; i += 1) {
        const auto& k = road.known[i];
        if(k.road_m < 0 || k.idx >= db.points.size()) {
            continue;
        }
        const auto& p   = db.points[k.idx];
        const auto  cur = active && idx == k.idx;
        const auto  d   = k.road_m - moved;
        if(!enf_warns(p.kind) || d < -5.0 || d > enf_start_m(p) + (cur ? keep_m : 0.0) || d >= best_d) {
            continue;
        }
        // the car comes along the road: seen from the point against its direction
        if(!enf_sector_ok(p, std::fmod(k.bearing + 180.0, 360.0))) {
            continue;
        }
        found  = true;
        best   = k.idx;
        best_d = d;
    }

    // what to measure next: nearest first, not behind us
    struct Cand {
        uint32_t idx;
        double   d;
    };
    auto cands = std::array<Cand, EnfRoad::max>();
    auto n     = size_t(0);
    auto limit = 0.0;
    db.for_each_near(pos, 2000.0 + keep_m, [&](const uint32_t k) {
        const auto& p = db.points[k];
        if(!enf_warns(p.kind)) {
            return;
        }
        const auto d   = geo::distance_m(pos, p.pos);
        const auto lim = enf_start_m(p) + keep_m;
        if(d > lim || (d > 30.0 && std::abs(geo::angle_diff_deg(heading_deg, geo::bearing_deg(pos, p.pos))) > keep_deg)) {
            return;
        }
        // insert sorted, keep the nearest `max`
        if(n == cands.size() && d >= cands[n - 1].d) {
            return;
        }
        auto j = std::min(n, cands.size() - 1);
        for(; j > 0 && cands[j - 1].d > d; j -= 1) {
            cands[j] = cands[j - 1];
        }
        cands[j] = {k, d};
        n        = std::min(n + 1, cands.size());
    });
    road.n_ask = n;
    for(auto i = size_t(0); i < n; i += 1) {
        road.ask[i] = cands[i].idx;
        limit       = std::max(limit, std::min(enf_start_m(db.points[cands[i].idx]) + keep_m, cands[i].d * road_ratio + 100.0));
    }
    road.limit_m = limit + moved;
    return step(db, found, best, best_d, speed_mps);
}
