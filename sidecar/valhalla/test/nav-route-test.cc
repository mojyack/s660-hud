// Minimal Valhalla embedding test for s660-hud nav.
//
// Demonstrates the exact path the app's Router will use: construct a
// tyr::actor_t from a config, hand it a JSON request, read back the JSON
// result. Prints the route summary (distance km / time s) so a caller can see
// how winding_factor / wide_factor / use_tolls change the chosen route.
//
//   nav-route-test <config.json> '<request-json>'
//   nav-route-test <config.json> @<request-json-file>
//   NAV_ROUTE_TEST_RAW=1 nav-route-test ...   (print the raw response JSON)
//
// Exit code 0 on a successful route, 1 otherwise.

#include <valhalla/config.h>
#include <valhalla/midgard/logging.h>
#include <valhalla/tyr/actor.h>

#include <rapidjson/document.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

namespace {

auto read_file(const std::string& path) -> std::string {
    auto in = std::ifstream(path);
    auto ss = std::stringstream();
    ss << in.rdbuf();
    return ss.str();
}

// decode a Valhalla polyline6 string into (lat, lon) pairs
auto decode_polyline6(const std::string& encoded) -> std::vector<std::pair<double, double>> {
    auto       points = std::vector<std::pair<double, double>>();
    auto       lat    = int64_t(0);
    auto       lon    = int64_t(0);
    auto       i      = size_t(0);
    const auto next   = [&]() -> int64_t {
        auto result = int64_t(0);
        auto shift  = 0;
        auto b      = 0;
        do {
            b = encoded[i++] - 63;
            result |= int64_t(b & 0x1f) << shift;
            shift += 5;
        } while(b >= 0x20 && i < encoded.size());
        return (result & 1) ? ~(result >> 1) : (result >> 1);
    };
    while(i < encoded.size()) {
        lat += next();
        lon += next();
        points.emplace_back(lat * 1e-6, lon * 1e-6);
    }
    return points;
}

// "turniness": total absolute heading change (degrees) per km of shape.
// Segments shorter than 5 m are merged to suppress digitizing noise.
auto turniness(const std::vector<std::pair<double, double>>& points) -> double {
    constexpr auto deg          = M_PI / 180;
    auto           total_turn   = 0.0;
    auto           total_len    = 0.0;
    auto           prev_heading = std::optional<double>();
    auto           anchor       = size_t(0);
    for(auto i = size_t(1); i < points.size(); i++) {
        const auto [lat0, lon0] = points[anchor];
        const auto [lat1, lon1] = points[i];
        const auto dx           = (lon1 - lon0) * std::cos(lat0 * deg) * 111320.0;
        const auto dy           = (lat1 - lat0) * 110540.0;
        const auto len          = std::hypot(dx, dy);
        if(len < 5.0) {
            continue;
        }
        const auto heading = std::atan2(dx, dy) / deg;
        if(prev_heading) {
            auto d = std::fmod(heading - *prev_heading + 540.0, 360.0) - 180.0;
            total_turn += std::abs(d);
        }
        prev_heading = heading;
        total_len += len;
        anchor = i;
    }
    return total_len > 0 ? total_turn / (total_len / 1000) : 0;
}

} // namespace

auto main(const int argc, const char** argv) -> int {
    if(argc < 3) {
        std::fprintf(stderr, "usage: %s <config.json> <request-json | @file>\n", argv[0]);
        return 2;
    }

    const auto config_path = std::string(argv[1]);
    auto       request     = std::string(argv[2]);
    if(!request.empty() && request[0] == '@') {
        request = read_file(request.substr(1));
    }

    // Valhalla logs to stdout by default; keep stdout for results.
    // type "" is the null logger (use it in the app unless debugging).
    valhalla::midgard::logging::Configure({{"type", "std_err"}});

    try {
        const auto& config = valhalla::config(config_path);
        auto        actor  = valhalla::tyr::actor_t(config, true);

        const auto json = actor.route(request);
        if(std::getenv("NAV_ROUTE_TEST_RAW") != nullptr) {
            std::printf("%s\n", json.c_str());
            return 0;
        }

        auto doc = rapidjson::Document();
        doc.Parse(json.c_str());
        if(doc.HasParseError() || !doc.HasMember("trip")) {
            std::fprintf(stderr, "no trip in response:\n%s\n", json.c_str());
            return 1;
        }

        const auto& summary = doc["trip"]["summary"];
        const auto  length  = summary["length"].GetDouble(); // km (default units)
        const auto  time    = summary["time"].GetDouble();   // seconds
        const auto  cost    = summary["cost"].GetDouble();   // costing units (~seconds)
        const auto  toll    = summary["has_toll"].GetBool();
        std::printf("OK length_km=%.3f time_s=%.1f cost=%.1f has_toll=%d\n", length, time, cost, toll ? 1 : 0);

        // also emit the encoded shape of each leg so routes can be compared
        const auto& legs = doc["trip"]["legs"];
        for(rapidjson::SizeType i = 0; i < legs.Size(); i++) {
            const auto shape = std::string(legs[i]["shape"].GetString());
            std::printf("turniness[%u]=%.1f deg/km\n", i, turniness(decode_polyline6(shape)));
            std::printf("shape[%u]=%s\n", i, shape.c_str());
        }
        return 0;
    } catch(const std::exception& e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
}
