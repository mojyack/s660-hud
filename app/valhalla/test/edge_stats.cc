// Histogram of DirectedEdge attributes that the s660-hud AutoCost extensions
// depend on (curvature, lanecount, classification), per hierarchy level.
// Weighted by edge length so short internal edges do not dominate.
//
//   edge_stats <config.json>

#include <valhalla/baldr/graphreader.h>
#include <valhalla/baldr/rapidjson_utils.h>
#include <valhalla/config.h>

#include <array>
#include <cstdio>
#include <string>

namespace {

constexpr auto class_names = std::array{"motorway", "trunk", "primary", "secondary", "tertiary", "unclassified", "residential", "service", "invalid"};

struct Stats {
    std::array<double, 16>     curvature  = {};
    std::array<double, 16>     lanes      = {};
    std::array<double, 9>      klass      = {};
    std::array<std::array<double, 16>, 9> curvature_by_class = {};
    double                     total      = 0;
};

auto print_hist(const char* const title, const double* const values, const size_t n, const double total) -> void {
    std::printf("  %s:\n", title);
    for(auto i = size_t(0); i < n; i++) {
        if(values[i] > 0) {
            std::printf("    %2zu: %10.1f km (%5.1f%%)\n", i, values[i] / 1000, 100 * values[i] / total);
        }
    }
}

} // namespace

auto main(const int argc, const char** argv) -> int {
    if(argc < 2) {
        std::fprintf(stderr, "usage: %s <config.json>\n", argv[0]);
        return 2;
    }
    const auto& config = valhalla::config(argv[1]);
    auto        reader = valhalla::baldr::GraphReader(config.get_child("mjolnir"));

    auto stats = std::array<Stats, 3>();
    for(const auto& tile_id : reader.GetTileSet()) {
        const auto tile = reader.GetGraphTile(tile_id);
        if(!tile || tile_id.level() > 2) {
            continue;
        }
        auto& s = stats[tile_id.level()];
        for(auto i = uint32_t(0); i < tile->header()->directededgecount(); i++) {
            const auto edge = tile->directededge(i);
            if(edge->is_shortcut() || edge->use() != valhalla::baldr::Use::kRoad || edge->link() || edge->internal()) {
                continue;
            }
            if(!(edge->forwardaccess() & valhalla::baldr::kAutoAccess)) {
                continue;
            }
            const auto len = double(edge->length());
            const auto rc  = static_cast<uint32_t>(edge->classification());
            s.curvature[edge->curvature()] += len;
            s.lanes[std::min(edge->lanecount(), 15u)] += len;
            s.klass[rc] += len;
            s.curvature_by_class[rc][edge->curvature()] += len;
            s.total += len;
        }
    }

    for(auto level = 0; level < 3; level++) {
        const auto& s = stats[level];
        std::printf("level %d: %.1f km of drivable road edges (both directions)\n", level, s.total / 1000);
        if(s.total == 0) {
            continue;
        }
        print_hist("curvature (0=straight..15)", s.curvature.data(), s.curvature.size(), s.total);
        print_hist("lanecount", s.lanes.data(), s.lanes.size(), s.total);
        std::printf("  classification:\n");
        for(auto i = 0; i < 9; i++) {
            if(s.klass[i] > 0) {
                auto mean = 0.0;
                for(auto c = 0; c < 16; c++) {
                    mean += c * s.curvature_by_class[i][c];
                }
                std::printf("    %-12s %10.1f km  mean curvature %.2f\n", class_names[i], s.klass[i] / 1000, mean / s.klass[i]);
            }
        }
    }
    return 0;
}
