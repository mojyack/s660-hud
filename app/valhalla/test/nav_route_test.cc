// Minimal Valhalla embedding test for s660-hud nav.
//
// Demonstrates the exact path the app's Router will use: construct a
// tyr::actor_t from a config, hand it a JSON request, read back the JSON
// result. Prints the route summary (distance km / time s) so a caller can see
// how winding_factor / wide_factor / use_tolls change the chosen route.
//
//   nav_route_test <config.json> '<request-json>'
//   nav_route_test <config.json> @<request-json-file>
//
// Exit code 0 on a successful route, 1 otherwise.

#include <valhalla/config.h>
#include <valhalla/tyr/actor.h>

#include <rapidjson/document.h>

#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

namespace {

auto read_file(const std::string& path) -> std::string {
    auto in = std::ifstream(path);
    auto ss = std::stringstream();
    ss << in.rdbuf();
    return ss.str();
}

} // namespace

auto main(const int argc, const char** argv) -> int {
    if(argc < 3) {
        std::fprintf(stderr, "usage: %s <config.json> <request-json | @file>\n", argv[0]);
        return 2;
    }

    const auto config_path = std::string(argv[1]);
    auto request = std::string(argv[2]);
    if(!request.empty() && request[0] == '@') {
        request = read_file(request.substr(1));
    }

    try {
        const auto& config = valhalla::config(config_path);
        auto actor = valhalla::tyr::actor_t(config, true);

        const auto json = actor.route(request);

        auto doc = rapidjson::Document();
        doc.Parse(json.c_str());
        if(doc.HasParseError() || !doc.HasMember("trip")) {
            std::fprintf(stderr, "no trip in response:\n%s\n", json.c_str());
            return 1;
        }

        const auto& summary = doc["trip"]["summary"];
        const auto length = summary["length"].GetDouble();  // km (default units)
        const auto time = summary["time"].GetDouble();       // seconds
        std::printf("OK length_km=%.3f time_s=%.1f\n", length, time);

        // also emit the encoded shape of each leg so routes can be compared
        const auto& legs = doc["trip"]["legs"];
        for(rapidjson::SizeType i = 0; i < legs.Size(); i++) {
            std::printf("shape[%u]=%s\n", i, legs[i]["shape"].GetString());
        }
        return 0;
    } catch(const std::exception& e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
}
