#include <chrono>
#include <cstdio>
#include <string>

#include <osmium/handler/node_locations_for_ways.hpp>
#include <osmium/index/map/sparse_mem_array.hpp>
#include <osmium/io/pbf_input.hpp>
#include <osmium/visitor.hpp>

#include "collector.hpp"
#include "writer.hpp"

// maptile: convert an OSM .pbf into the app's .nmap map tile file.
//   maptile <input.osm.pbf> <output.nmap>

using Index    = osmium::index::map::SparseMemArray<osmium::unsigned_object_id_type, osmium::Location>;
using LocHandler = osmium::handler::NodeLocationsForWays<Index>;

auto main(const int argc, const char** argv) -> int {
    if(argc != 3) {
        fprintf(stderr, "usage: %s <input.osm.pbf> <output.nmap>\n", argv[0]);
        return 1;
    }
    const auto input  = std::string(argv[1]);
    const auto output = std::string(argv[2]);

    const auto t0 = std::chrono::steady_clock::now();

    auto collector = maptile::Collector();
    try {
        auto reader = osmium::io::Reader(input, osmium::osm_entity_bits::node | osmium::osm_entity_bits::way);
        auto index  = Index();
        auto loc    = LocHandler(index);
        loc.ignore_errors(); // clipped extracts miss some nodes; just drop those points
        osmium::apply(reader, loc, collector);
        reader.close();
    } catch(const std::exception& e) {
        fprintf(stderr, "[maptile] read error: %s\n", e.what());
        return 2;
    }

    const auto t1 = std::chrono::steady_clock::now();
    fprintf(stderr, "[maptile] collected roads=%zu lines=%zu water=%zu labels=%zu coast_segs=%zu (%.1fs)\n",
            collector.roads.size(), collector.lines.size(), collector.areas.size(),
            collector.labels.size(), collector.coast.size(),
            std::chrono::duration<double>(t1 - t0).count());

    // zoom levels: detail / mid / wide (ground m/px bands)
    const auto specs = std::vector<maptile::Writer::ZoomSpec>{
        // min   max    maxRoadKind                     roadTol areaTol labelRank lines  minArea(merc m^2)
        {0.f, 8.f, int(nmap::RoadKind::service), 2.0, 3.0, 6, true, 2.0e4},
        {8.f, 25.f, int(nmap::RoadKind::tertiary), 8.0, 12.0, 4, true, 2.0e5},
        {25.f, 1e9f, int(nmap::RoadKind::primary), 40.0, 60.0, 2, false, 5.0e6},
    };

    auto writer = maptile::Writer();
    const auto buf = writer.build(collector, specs);

    auto* const f = fopen(output.c_str(), "wb");
    if(f == nullptr) {
        fprintf(stderr, "[maptile] cannot open output %s\n", output.c_str());
        return 3;
    }
    fwrite(buf.data(), 1, buf.size(), f);
    fclose(f);

    const auto t2 = std::chrono::steady_clock::now();
    fprintf(stderr, "[maptile] wrote %s: %.1f MiB (%.1fs total)\n", output.c_str(),
            buf.size() / 1048576.0, std::chrono::duration<double>(t2 - t0).count());
    return 0;
}
