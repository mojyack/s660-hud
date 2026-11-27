#include "valhalla-router.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <format>

#include <boost/property_tree/json_parser.hpp>
#include <boost/property_tree/ptree.hpp>
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
#include <valhalla/midgard/logging.h>
#include <valhalla/proto/api.pb.h>
#include <valhalla/tyr/actor.h>
#pragma GCC diagnostic pop

// valhalla/midgard/logging.h defines its own LOG_* macros; use cutil's
#undef LOG_ERROR
#undef LOG_WARN
#undef LOG_INFO
#undef LOG_DEBUG
#undef LOG_TRACE
#include "../core/log.hpp"

namespace {
// decode a Valhalla polyline6 string into lat/lon
auto decode_polyline6(const std::string& enc) -> std::vector<LatLon> {
    auto       pts  = std::vector<LatLon>();
    auto       lat  = int64_t(0);
    auto       lon  = int64_t(0);
    auto       i    = size_t(0);
    const auto next = [&]() -> int64_t {
        auto result = int64_t(0);
        auto shift  = 0;
        auto b      = 0;
        do {
            if(i >= enc.size()) {
                break;
            }
            b = enc[i] - 63;
            i += 1;
            result |= int64_t(b & 0x1f) << shift;
            shift += 5;
        } while(b >= 0x20);
        return (result & 1) != 0 ? ~(result >> 1) : (result >> 1);
    };
    while(i < enc.size()) {
        lat += next();
        lon += next();
        pts.push_back(LatLon{double(lat) * 1e-6, double(lon) * 1e-6});
    }
    return pts;
}

using VManeuver = valhalla::DirectionsLeg_Maneuver;

auto map_type(const VManeuver& m) -> std::pair<ManeuverType, TurnDir> {
    using T = VManeuver;
    switch(m.type()) {
    case T::kStart:
    case T::kStartRight:
    case T::kStartLeft:
        return {ManeuverType::start, TurnDir::straight};
    case T::kDestination:
    case T::kDestinationRight:
    case T::kDestinationLeft:
        return {ManeuverType::destination, TurnDir::none};
    case T::kBecomes:
    case T::kContinue:
        return {ManeuverType::turn, TurnDir::straight};
    case T::kSlightRight:
        return {ManeuverType::turn, TurnDir::slight_right};
    case T::kRight:
        return {ManeuverType::turn, TurnDir::right};
    case T::kSharpRight:
        return {ManeuverType::turn, TurnDir::sharp_right};
    case T::kUturnRight:
    case T::kUturnLeft:
        return {ManeuverType::turn, TurnDir::uturn};
    case T::kSharpLeft:
        return {ManeuverType::turn, TurnDir::sharp_left};
    case T::kLeft:
        return {ManeuverType::turn, TurnDir::left};
    case T::kSlightLeft:
        return {ManeuverType::turn, TurnDir::slight_left};
    case T::kRampStraight:
        return {ManeuverType::exit, TurnDir::straight};
    case T::kRampRight:
    case T::kExitRight:
        return {ManeuverType::exit, TurnDir::slight_right};
    case T::kRampLeft:
    case T::kExitLeft:
        return {ManeuverType::exit, TurnDir::slight_left};
    case T::kStayStraight:
        return {ManeuverType::fork, TurnDir::straight};
    case T::kStayRight:
        return {ManeuverType::fork, TurnDir::slight_right};
    case T::kStayLeft:
        return {ManeuverType::fork, TurnDir::slight_left};
    case T::kMerge:
        return {ManeuverType::merge, TurnDir::straight};
    case T::kMergeRight:
        return {ManeuverType::merge, TurnDir::slight_right};
    case T::kMergeLeft:
        return {ManeuverType::merge, TurnDir::slight_left};
    case T::kRoundaboutEnter:
    case T::kRoundaboutExit: {
        // direction from the overall turn degree (clockwise)
        const auto d   = int(m.turn_degree()) % 360;
        const auto dir = d < 30 || d > 330 ? TurnDir::straight
                         : d < 150         ? TurnDir::right
                         : d < 210         ? TurnDir::uturn
                                           : TurnDir::left;
        return {ManeuverType::roundabout, dir};
    }
    default:
        return {ManeuverType::turn, TurnDir::straight};
    }
}

// name preferred over route numbers (street_names mixes "33" with "国道33号" / "松山市道 花園町線")
auto pick_names(const google::protobuf::RepeatedPtrField<valhalla::StreetName>& names) -> std::pair<std::string, std::string> {
    auto name = std::string();
    auto ref  = std::string();
    for(const auto& n : names) {
        // Japanese refs ("56", "E11") are not always flagged as route numbers;
        // treat all-ASCII values as refs (names are in Japanese)
        const auto ascii = std::ranges::all_of(n.value(), [](const char c) { return (static_cast<unsigned char>(c) & 0x80) == 0; });
        if(n.is_route_number() || ascii) {
            if(ref.empty()) {
                ref = n.value();
            }
        } else if(name.empty()) {
            name = n.value();
        }
    }
    return {name, ref};
}

auto join_sign(const google::protobuf::RepeatedPtrField<valhalla::TripSignElement>& el, const size_t max_n = 2) -> std::string {
    auto out = std::string();
    auto n   = size_t(0);
    for(const auto& e : el) {
        if(e.text().empty() || n >= max_n) {
            continue;
        }
        // skip bare route numbers when a place name is also on the sign
        const auto numeric = std::ranges::all_of(e.text(), [](const char c) { return (static_cast<unsigned char>(c) & 0x80) == 0; });
        if(numeric && el.size() > 1) {
            continue;
        }
        if(!out.empty()) {
            out += "・";
        }
        out += e.text();
        n += 1;
    }
    return out;
}

auto make_error(const RouteRequest& req, std::string msg) -> Route {
    auto r    = Route{};
    r.options = req.options;
    r.id      = req.id;
    r.error   = std::move(msg);
    return r;
}
} // namespace

// valhalla.json with Valhalla's logging set up (stdout is the app's: Valhalla
// logs nothing, NAV_VALHALLA_LOG=1 sends it to stderr). Throws on errors.
auto valhalla_config(const std::string& path) -> boost::property_tree::ptree {
    namespace fs = std::filesystem;
    if(const auto* const env = std::getenv("NAV_VALHALLA_LOG"); env != nullptr && env[0] == '1') {
        valhalla::midgard::logging::Configure({{"type", "std_err"}, {"color", ""}});
    } else {
        valhalla::midgard::logging::Configure({{"type", ""}});
    }
    auto cfg = boost::property_tree::ptree();
    boost::property_tree::read_json(path, cfg);
    // the generated config holds absolute paths; prefer the files that sit
    // next to valhalla.json so the data dir can be moved
    const auto dir = fs::path(path).parent_path();
    auto       ec  = std::error_code();
    if(fs::exists(dir / "tiles.tar", ec)) {
        cfg.put("mjolnir.tile_extract", (dir / "tiles.tar").string());
    }
    if(fs::is_directory(dir / "tiles", ec)) {
        cfg.put("mjolnir.tile_dir", (dir / "tiles").string());
    }
    return cfg;
}

ValhallaRouter::ValhallaRouter(std::string config)
    : config_path(std::move(config)) {}

ValhallaRouter::~ValhallaRouter() = default;

auto ValhallaRouter::ensure_actor() -> bool {
    if(actor) {
        return true;
    }
    if(init_tried) {
        return false;
    }
    init_tried = true;
    try {
        const auto t0  = std::chrono::steady_clock::now();
        const auto cfg = valhalla_config(config_path);
        actor          = std::make_unique<valhalla::tyr::actor_t>(cfg, true);
        const auto dt  = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        LOG_INFO(logger, "valhalla: loaded {} in {:.2f}s (extract {})", config_path, dt, cfg.get<std::string>("mjolnir.tile_extract", "?"));
        return true;
    } catch(const std::exception& e) {
        init_error = std::format("valhalla init failed ({}): {}", config_path, e.what());
        LOG_ERROR(logger, "{}", init_error);
        actor.reset();
        return false;
    }
}

auto ValhallaRouter::build_request(const RouteRequest& req) -> std::string {
    auto origin = std::format(R"({{"lat":{:.7f},"lon":{:.7f})", req.from.lat, req.from.lon);
    if(req.heading) {
        // reroute: leave in the current direction of travel (no U-turn back)
        auto h = std::fmod(*req.heading, 360.0);
        if(h < 0) {
            h += 360.0;
        }
        origin += std::format(R"(,"heading":{},"heading_tolerance":45)", int(h + 0.5) % 360);
    }
    origin += "}";
    auto co = std::string();
    if(!req.options.use_tolls) {
        co += R"("exclude_tolls":true,)";
    }
    if(req.options.winding) {
        // 02 §5: long searches would otherwise never descend to the curvy
        // secondary/tertiary roads; costs ~2x search time (0.2 -> 0.4 s, 120 km)
        co += R"("winding_factor":1,"disable_hierarchy_pruning":true,)";
    }
    if(req.options.wide) {
        co += R"("wide_factor":1,)";
    }
    if(!co.empty()) {
        co.pop_back();
    }
    return std::format(R"({{"locations":[{},{{"lat":{:.7f},"lon":{:.7f}}}],"costing":"auto","costing_options":{{"auto":{{{}}}}},"language":"ja-JP","units":"kilometers"}})",
                       origin, req.to.lat, req.to.lon, co);
}

auto ValhallaRouter::solve(const RouteRequest& req) -> Route {
    const auto t0 = std::chrono::steady_clock::now();
    if(!ensure_actor()) {
        return make_error(req, init_error);
    }
    const auto json = build_request(req);
    LOG_DEBUG(logger, "valhalla request: {}", json);

    auto api = valhalla::Api();
    try {
        actor->route(json, nullptr, &api);
    } catch(const std::exception& e) {
        const auto r = make_error(req, std::format("route #{}: no route: {}", req.id, e.what()));
        LOG_WARN(logger, "{}", r.error);
        // a failed request can leave the workers in a bad state; start clean next time
        actor->cleanup();
        return r;
    }

    if(api.directions().routes_size() == 0 || api.directions().routes(0).legs_size() == 0) {
        const auto r = make_error(req, std::format("route #{}: empty response", req.id));
        LOG_WARN(logger, "{}", r.error);
        return r;
    }

    auto route    = Route{};
    route.options = req.options;
    route.id      = req.id;

    // only one leg (two locations); still concatenate defensively
    const auto& droute = api.directions().routes(0);
    for(const auto& leg : droute.legs()) {
        const auto base = route.shape.empty() ? size_t(0) : route.shape.size() - 1;
        auto       pts  = decode_polyline6(leg.shape());
        if(!route.shape.empty() && !pts.empty()) {
            pts.erase(pts.begin()); // shared joint
        }
        route.shape.insert(route.shape.end(), pts.begin(), pts.end());
        route.length_m += leg.summary().length() * 1000.0;
        route.duration_s += leg.summary().time();
        route.has_toll = route.has_toll || leg.summary().has_toll();

        const auto& ms = leg.maneuver();
        for(auto i = 0; i < ms.size(); i += 1) {
            const auto& vm = ms[i];
            // drop intermediate start/destination pairs between legs
            if(base > 0 && i == 0) {
                continue;
            }
            const auto [type, dir] = map_type(vm);
            auto m                 = Maneuver{};
            m.type                 = type;
            m.dir                  = dir;
            m.shape_index          = base + vm.begin_shape_index();
            m.length_m             = i > 0 ? ms[i - 1].length() * 1000.0 : 0.0;
            auto [name, ref]       = pick_names(vm.street_name());
            if(name.empty()) {
                // e.g. street_names ["16"], begin_street_names ["松山伊予線","16"]
                const auto [bname, bref] = pick_names(vm.begin_street_name());
                name                     = bname;
                if(ref.empty()) {
                    ref = bref;
                }
            }
            m.road_name = !name.empty() ? name : ref;
            m.road_ref  = ref;
            if(vm.has_sign()) {
                const auto& s = vm.sign();
                m.toward      = join_sign(s.exit_toward_locations());
                if(m.toward.empty()) {
                    m.toward = join_sign(s.guide_toward_locations());
                }
                if(m.toward.empty()) {
                    m.toward = join_sign(s.exit_onto_streets());
                }
                if(m.toward.empty()) {
                    m.toward = join_sign(s.guide_onto_streets());
                }
                m.junction = join_sign(s.junction_names(), 1);
                if(m.junction.empty()) {
                    m.junction = join_sign(s.exit_names(), 1);
                }
            }
            m.instruction = vm.text_instruction();
            m.after_m     = vm.length() * 1000.0;
            m.after_s     = vm.time();
            m.toll        = vm.portions_toll();
            m.turn_degree = int(vm.turn_degree());
            m.is_highway  = vm.portions_highway(); // refined below from the edges
            route.maneuvers.push_back(std::move(m));
        }
    }
    if(route.shape.size() < 2) {
        const auto r = make_error(req, std::format("route #{}: degenerate shape", req.id));
        LOG_WARN(logger, "{}", r.error);
        return r;
    }

    // per-point speed / road class from the trip path (edge attributes)
    const auto n = route.shape.size();
    route.speed_mps.assign(n, 13.9f);
    route.road_class.assign(n, uint8_t(valhalla::kResidential));
    if(api.trip().routes_size() > 0) {
        auto base = size_t(0);
        for(const auto& tleg : api.trip().routes(0).legs()) {
            auto last_end = size_t(0);
            for(const auto& node : tleg.node()) {
                if(!node.has_edge()) {
                    continue;
                }
                const auto& e   = node.edge();
                const auto  lim = e.speed_limit();
                auto        kmh = (lim > 0 && lim < 255) ? float(lim) : e.speed();
                if(kmh < 5) {
                    kmh = 5;
                }
                const auto b = base + e.begin_shape_index();
                const auto t = std::min(n - 1, base + e.end_shape_index());
                for(auto k = b; k < t && k < n; k += 1) {
                    route.speed_mps[k]  = kmh / 3.6f;
                    route.road_class[k] = uint8_t(e.road_class());
                }
                last_end       = t;
                route.cost     = node.cost().elapsed_cost().cost();
                const auto len = e.length_km() * 1000.0;
                if(e.toll()) {
                    route.toll_m += len;
                }
                if(e.road_class() == valhalla::kMotorway) {
                    route.highway_m += len;
                }
            }
            // final node carries the total cost
            if(tleg.node_size() > 0) {
                route.cost = tleg.node(tleg.node_size() - 1).cost().elapsed_cost().cost();
            }
            if(last_end > 0 && last_end < n) {
                route.speed_mps[last_end]  = route.speed_mps[last_end - 1];
                route.road_class[last_end] = route.road_class[last_end - 1];
            }
            base = last_end;
        }
        // highway thresholds (1 km / 300 m) apply when the road leading up to
        // a maneuver is a motorway (approach), or the maneuver enters one
        for(auto& m : route.maneuvers) {
            const auto idx = std::min(m.shape_index, n - 1);
            const auto in  = idx > 0 ? route.road_class[idx - 1] : route.road_class[idx];
            m.is_highway   = m.is_highway || in == uint8_t(valhalla::kMotorway) ||
                             (m.type != ManeuverType::destination && route.road_class[idx] == uint8_t(valhalla::kMotorway));
        }
    }
    // guarantee the start / destination framing RouteTracker relies on
    if(route.maneuvers.empty() || route.maneuvers.front().type != ManeuverType::start) {
        route.maneuvers.insert(route.maneuvers.begin(), Maneuver{.type = ManeuverType::start, .dir = TurnDir::straight});
    }
    if(route.maneuvers.back().type != ManeuverType::destination) {
        route.maneuvers.push_back(Maneuver{.type = ManeuverType::destination, .dir = TurnDir::none, .shape_index = n - 1});
    }
    route.maneuvers.back().shape_index = n - 1;

    solved += 1;
    route.solve_s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    LOG_INFO(logger, "route #{}: {:.1f}km {:.0f}s, solved in {:.2f}s (toll={} wind={} wide={}{}; toll {:.1f}km, {} maneuvers, {} points)",
             req.id, route.length_m / 1000.0, route.duration_s, route.solve_s, req.options.use_tolls, req.options.winding, req.options.wide,
             req.heading ? std::format(", heading {:.0f}", *req.heading) : std::string(), route.toll_m / 1000.0, route.maneuvers.size(), n);
    return route;
}

// the entry point of libsidecar-valhalla.so (ModuleRouter, router.hpp)
extern "C" auto sidecar_valhalla_router(const char* const config) -> Router* {
    return new ValhallaRouter(config);
}
