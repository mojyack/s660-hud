// routecmp: solve one origin/destination under several search conditions with
// the app's ValhallaRouter and print a comparison table (task 05 §D).
//
//   routecmp [--config data/valhalla/valhalla.json] (--preset NAME | FROM TO) [COND...]
//     FROM / TO   lat,lon
//     COND        comma list of toll|notoll|winding|wide ("-" = defaults);
//                 default set: - notoll winding wide
//   --heading DEG    origin heading (as a reroute would send)
//   --geojson FILE   write every route as a GeoJSON LineString feature
//
// Columns: km, min, toll km, motorway km, turn (deg/km of shape heading change,
// segments < 5 m merged), cost, solve s, and "diff km": the length of this
// route that lies more than 30 m away from the first (baseline) route.
// The last line is the union bbox of all routes.

#include <cctype>
#include <cmath>
#include <cstdio>
#include <format>
#include <fstream>
#include <optional>
#include <string>
#include <vector>

#include "../../src/nav/valhalla-router.hpp"
#include "presets.hpp"

namespace {
// "lat,lon"
auto parse_latlon(const std::string& s) -> std::optional<LatLon> {
    auto p = LatLon{};
    if(std::sscanf(s.c_str(), "%lf,%lf", &p.lat, &p.lon) != 2) {
        return std::nullopt;
    }
    return p;
}

struct Xy {
    double x;
    double y;
};

auto to_xy(const LatLon p, const double lat0) -> Xy {
    return {p.lon * geo::m_per_deg_lon * std::cos(lat0 * geo::deg2rad), p.lat * geo::m_per_deg_lat};
}

auto seg_dist(const Xy p, const Xy a, const Xy b) -> double {
    const auto dx = b.x - a.x;
    const auto dy = b.y - a.y;
    const auto l2 = dx * dx + dy * dy;
    auto       t  = l2 > 0 ? ((p.x - a.x) * dx + (p.y - a.y) * dy) / l2 : 0.0;
    t             = std::max(0.0, std::min(1.0, t));
    return std::hypot(p.x - (a.x + t * dx), p.y - (a.y + t * dy));
}

// length of `b` farther than `tol` meters from polyline `a`
auto diff_length(const std::vector<LatLon>& a, const std::vector<LatLon>& b, const double tol) -> double {
    if(a.size() < 2 || b.size() < 2) {
        return 0;
    }
    const auto lat0 = a.front().lat;
    auto       axy  = std::vector<Xy>();
    for(const auto& p : a) {
        axy.push_back(to_xy(p, lat0));
    }
    const auto far = [&](const Xy p) {
        for(auto i = size_t(1); i < axy.size(); i += 1) {
            // cheap reject on the segment's bbox
            const auto& s0 = axy[i - 1];
            const auto& s1 = axy[i];
            if(p.x < std::min(s0.x, s1.x) - tol || p.x > std::max(s0.x, s1.x) + tol ||
               p.y < std::min(s0.y, s1.y) - tol || p.y > std::max(s0.y, s1.y) + tol) {
                continue;
            }
            if(seg_dist(p, s0, s1) <= tol) {
                return false;
            }
        }
        return true;
    };
    auto total = 0.0;
    auto prev  = to_xy(b[0], lat0);
    auto pfar  = far(prev);
    for(auto i = size_t(1); i < b.size(); i += 1) {
        const auto cur = to_xy(b[i], lat0);
        const auto len = std::hypot(cur.x - prev.x, cur.y - prev.y);
        // sample the midpoint too, so long straight segments are judged fairly
        const auto mid  = Xy{(cur.x + prev.x) / 2, (cur.y + prev.y) / 2};
        const auto cfar = far(cur);
        const auto mfar = len > 2 * tol ? far(mid) : (pfar && cfar);
        total += len * ((pfar ? 1 : 0) + (mfar ? 2 : 0) + (cfar ? 1 : 0)) / 4.0;
        prev = cur;
        pfar = cfar;
    }
    return total;
}

auto turniness(const std::vector<LatLon>& pts) -> double {
    auto total_turn = 0.0;
    auto total_len  = 0.0;
    auto prev_hd    = std::optional<double>();
    auto anchor     = size_t(0);
    for(auto i = size_t(1); i < pts.size(); i += 1) {
        const auto len = geo::distance_m(pts[anchor], pts[i]);
        if(len < 5.0) {
            continue;
        }
        const auto hd = geo::bearing_deg(pts[anchor], pts[i]);
        if(prev_hd) {
            total_turn += std::abs(geo::angle_diff_deg(*prev_hd, hd));
        }
        prev_hd = hd;
        total_len += len;
        anchor = i;
    }
    return total_len > 0 ? total_turn / (total_len / 1000) : 0;
}

auto parse_cond(const std::string& list, SearchOptions o) -> std::optional<SearchOptions> {
    if(list == "-") {
        return o;
    }
    auto pos = size_t(0);
    while(pos <= list.size()) {
        const auto comma = list.find(',', pos);
        const auto tok   = list.substr(pos, comma == std::string::npos ? std::string::npos : comma - pos);
        if(tok == "toll") {
            o.use_tolls = true;
        } else if(tok == "notoll") {
            o.use_tolls = false;
        } else if(tok == "winding") {
            o.winding = true;
        } else if(tok == "nowinding") {
            o.winding = false;
        } else if(tok == "wide") {
            o.wide = true;
        } else if(tok == "nowide") {
            o.wide = false;
        } else if(!tok.empty()) {
            return std::nullopt;
        }
        if(comma == std::string::npos) {
            break;
        }
        pos = comma + 1;
    }
    return o;
}

auto cond_name(const SearchOptions& o) -> std::string {
    auto s = std::string(o.use_tolls ? "toll" : "notoll");
    if(o.winding) {
        s += "+winding";
    }
    if(o.wide) {
        s += "+wide";
    }
    return s;
}
} // namespace

auto main(const int argc, char** const argv) -> int {
    auto config  = std::string("data/valhalla/valhalla.json");
    auto from    = std::optional<LatLon>();
    auto to      = std::optional<LatLon>();
    auto heading = std::optional<double>();
    auto geojson = std::string();
    auto conds   = std::vector<std::string>();
    auto speeds  = false;
    auto mans    = false;
    for(auto i = 1; i < argc; i += 1) {
        const auto a = std::string(argv[i]);
        if(a == "--config" && i + 1 < argc) {
            config = argv[++i];
        } else if(a == "--geojson" && i + 1 < argc) {
            geojson = argv[++i];
        } else if(a == "--maneuvers") {
            mans = true;
        } else if(a == "--speeds") {
            speeds = true;
        } else if(a == "--heading" && i + 1 < argc) {
            heading = std::strtod(argv[++i], nullptr);
        } else if(a == "--preset" && i + 1 < argc) {
            const auto p = find_preset(argv[++i]);
            if(!p) {
                std::fprintf(stderr, "unknown preset %s\n", argv[i]);
                return 2;
            }
            from = p->from;
            to   = p->to;
        } else if(const auto is_coord = !a.empty() && (std::isdigit(a[0]) != 0 || (a[0] == '-' && a.size() > 1 && std::isdigit(a[1]) != 0));
                  is_coord && (!from || !to)) {
            (from ? to : from) = parse_latlon(a);
        } else {
            conds.push_back(a);
        }
    }
    if(!from || !to) {
        std::fprintf(stderr, "usage: %s [--config CFG] [--heading DEG] [--geojson OUT] (--preset NAME | FROM TO) [COND...]\n", argv[0]);
        return 2;
    }
    if(conds.empty()) {
        conds = {"-", "notoll", "winding", "wide"};
    }

    auto router = ValhallaRouter(config);
    auto routes = std::vector<Route>();
    std::printf("from %.6f,%.6f to %.6f,%.6f (straight %.1f km)\n", from->lat, from->lon, to->lat, to->lon, geo::distance_m(*from, *to) / 1000);
    std::printf("| cond | km | min | toll km | motorway km | turn deg/km | cost | solve s | diff km |\n");
    std::printf("|---|---|---|---|---|---|---|---|---|\n");
    auto id = uint64_t(0);
    for(const auto& c : conds) {
        const auto o = parse_cond(c, SearchOptions{});
        if(!o) {
            std::fprintf(stderr, "bad condition %s\n", c.c_str());
            return 2;
        }
        id += 1;
        const auto r = router.solve(RouteRequest{*from, *to, *o, heading, id});
        if(!r.error.empty()) {
            std::printf("| %s | error: %s |\n", cond_name(*o).c_str(), r.error.c_str());
            routes.push_back(r);
            continue;
        }
        const auto diff = routes.empty() ? 0.0 : diff_length(routes.front().shape, r.shape, 30.0);
        std::printf("| %s | %.2f | %.1f | %.1f | %.1f | %.0f | %.0f | %.2f | %.2f |\n", cond_name(*o).c_str(), r.length_m / 1000,
                    r.duration_s / 60, r.toll_m / 1000, r.highway_m / 1000, turniness(r.shape), r.cost, r.solve_s, diff / 1000);
        if(mans) {
            for(const auto& m : r.maneuvers) {
                std::printf("    [%zu] type=%d dir=%d hw=%d toll=%d in=%.0fm name='%s' ref='%s' toward='%s' junction='%s' | %s\n", m.shape_index,
                            int(m.type), int(m.dir), m.is_highway, m.toll, m.length_m, m.road_name.c_str(), m.road_ref.c_str(),
                            m.toward.c_str(), m.junction.c_str(), m.instruction.c_str());
            }
        }
        if(speeds) {
            // km per (road class, target speed km/h): what DummyGnss will drive
            static const char* const cls[] = {"motorway", "trunk", "primary", "secondary", "tertiary", "unclassified", "residential", "service"};
            auto                     hist  = std::vector<std::vector<double>>(8, std::vector<double>(15, 0.0));
            for(auto k = size_t(1); k < r.shape.size(); k += 1) {
                const auto c = std::min<size_t>(r.road_class[k - 1], 7);
                const auto v = std::min<size_t>(size_t(r.speed_mps[k - 1] * 3.6f + 0.5f) / 10, 14);
                hist[c][v] += geo::distance_m(r.shape[k - 1], r.shape[k]) / 1000;
            }
            for(auto c = 0; c < 8; c += 1) {
                auto line = std::string();
                for(auto v = 0; v < 15; v += 1) {
                    if(hist[c][v] >= 0.05) {
                        line += std::format(" {}km/h:{:.1f}km", v * 10, hist[c][v]);
                    }
                }
                if(!line.empty()) {
                    std::printf("    %-12s%s\n", cls[c], line.c_str());
                }
            }
        }
        routes.push_back(r);
    }
    // union bbox (+3% margin)
    auto lo = LatLon{90, 180};
    auto hi = LatLon{-90, -180};
    for(const auto& r : routes) {
        for(const auto& p : r.shape) {
            lo.lat = std::min(lo.lat, p.lat);
            lo.lon = std::min(lo.lon, p.lon);
            hi.lat = std::max(hi.lat, p.lat);
            hi.lon = std::max(hi.lon, p.lon);
        }
    }
    const auto mlat = (hi.lat - lo.lat) * 0.03;
    const auto mlon = (hi.lon - lo.lon) * 0.03;
    std::printf("bbox %.5f,%.5f,%.5f,%.5f\n", lo.lat - mlat, lo.lon - mlon, hi.lat + mlat, hi.lon + mlon);

    if(!geojson.empty()) {
        auto out = std::ofstream(geojson);
        out << R"({"type":"FeatureCollection","features":[)";
        for(auto i = size_t(0); i < routes.size(); i += 1) {
            out << (i > 0 ? "," : "") << R"({"type":"Feature","properties":{"cond":")" << conds[i] << R"("},"geometry":{"type":"LineString","coordinates":[)";
            for(auto k = size_t(0); k < routes[i].shape.size(); k += 1) {
                out << (k > 0 ? "," : "") << "[" << routes[i].shape[k].lon << "," << routes[i].shape[k].lat << "]";
            }
            out << "]}}";
        }
        out << "]}\n";
    }
    return 0;
}
