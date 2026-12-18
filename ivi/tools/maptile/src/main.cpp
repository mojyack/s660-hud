#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include <sys/resource.h>
#include <unistd.h>

#include <osmium/area/assembler.hpp>
#include <osmium/area/multipolygon_manager.hpp>
#include <osmium/handler/node_locations_for_ways.hpp>
#include <osmium/index/map/all.hpp>
#include <osmium/io/pbf_input.hpp>
#include <osmium/relations/relations_manager.hpp>
#include <osmium/tags/tags_filter.hpp>
#include <osmium/visitor.hpp>

#include "collector.hpp"
#include "tiler.hpp"
#include "water.hpp"

// maptile: OSM .pbf (+ sea polygons) -> .nmap (src/map/FORMAT.md)
//
//   maptile [--water SHP]... [--bbox minlon,minlat,maxlon,maxlat]
//           [--index TYPE] <input.osm.pbf> <output.nmap>
//
// --bbox   clip everything to this lon/lat box (use the extract's bounds)
// --index  osmium node location index (default flex_mem). For all of Japan on
//          an 8GB machine use e.g. "sparse_file_array,/path/to/nodes.idx"

namespace {
using Clock = std::chrono::steady_clock;

auto seconds_since(const Clock::time_point t) -> double {
    return std::chrono::duration<double>(Clock::now() - t).count();
}

auto max_rss_mib() -> double {
    auto ru = rusage{};
    getrusage(RUSAGE_SELF, &ru);
    return ru.ru_maxrss / 1024.0;
}

// level list: ground m/px range, tile size, simplification, etc.
// (rules for what goes on which level: tiler.hpp line_max_level / road_label_rule
//  and Collector::node)
const auto levels = std::vector<maptile::LevelSpec>{
    // min    max   tile(m)  tol(m) min_area(m2) road label: min len, spacing (m), min minor road len (m)
    {0.f, 4.f, 1024, 0.5, 400, 60, 500},
    {4.f, 6.5f, 4096, 1.5, 4000, 150, 1500},
    {6.5f, 10.f, 8192, 2.5, 1e4, 250, 2500, 300},
    {10.f, 30.f, 16384, 5, 4e4, 400, 4000},
    {30.f, 120.f, 65536, 20, 6e5, 1500, 12000},
    {120.f, 1e9f, 262144, 80, 1e7, 1e12, 1e12},
};

// from this level on, bridges/tunnels are not distinguished and lines are re-merged
constexpr auto coarse_from = size_t(3);

auto usage(const char* const argv0) -> int {
    fprintf(stderr, "usage: %s [--water SHP]... [--bbox minlon,minlat,maxlon,maxlat] [--index TYPE] <input.osm.pbf> <output.nmap>\n", argv0);
    return 1;
}
} // namespace

auto main(const int argc, const char* const* const argv) -> int {
    auto waters     = std::vector<std::string>();
    auto index_type = std::string("flex_mem");
    auto bbox       = maptile::Rect();
    auto has_bbox   = false;
    auto pos        = std::vector<std::string>();
    for(auto i = 1; i < argc; i += 1) {
        const auto a = std::string(argv[i]);
        if(a == "--water" && i + 1 < argc) {
            waters.emplace_back(argv[++i]);
        } else if(a == "--index" && i + 1 < argc) {
            index_type = argv[++i];
        } else if(a == "--bbox" && i + 1 < argc) {
            if(std::sscanf(argv[++i], "%lf,%lf,%lf,%lf", &bbox.minx, &bbox.miny, &bbox.maxx, &bbox.maxy) != 4 || !bbox.valid()) {
                return usage(argv[0]);
            }
            has_bbox = true;
        } else if(a.starts_with("--")) {
            return usage(argv[0]);
        } else {
            pos.push_back(a);
        }
    }
    if(pos.size() != 2) {
        return usage(argv[0]);
    }
    const auto& input  = pos[0];
    const auto& output = pos[1];
    const auto  t0     = Clock::now();

    auto store = maptile::Store();
    if(has_bbox) {
        const auto a   = mapns::to_merc(LatLon{bbox.miny, bbox.minx});
        const auto b   = mapns::to_merc(LatLon{bbox.maxy, bbox.maxx});
        store.clip     = maptile::Rect{a.x, a.y, b.x, b.y};
        store.has_clip = true;
    }

    // ---- read OSM: pass 1 relations (multipolygon water), pass 2 everything ----
    try {
        auto filter = osmium::TagsFilter(false);
        filter.add_rule(true, "natural", "water");
        filter.add_rule(true, "waterway", "riverbank");
        filter.add_rule(true, "landuse", "reservoir");
        filter.add_rule(true, "landuse", "basin");
        auto cfg = osmium::area::Assembler::config_type();
        auto mp  = osmium::area::MultipolygonManager<osmium::area::Assembler>(cfg, filter);
        osmium::relations::read_relations(osmium::io::File(input), mp);
        fprintf(stderr, "[maptile] pass 1 (relations) done (%.1fs)\n", seconds_since(t0));

        using IndexType     = osmium::index::map::Map<osmium::unsigned_object_id_type, osmium::Location>;
        const auto& factory = osmium::index::MapFactory<osmium::unsigned_object_id_type, osmium::Location>::instance();
        auto        index   = factory.create_map(index_type);
        auto        loc     = osmium::handler::NodeLocationsForWays<IndexType>(*index);
        loc.ignore_errors(); // extracts reference nodes outside the cut

        auto collector = maptile::Collector(store);
        auto reader    = osmium::io::Reader(input, osmium::osm_entity_bits::nwr);
        osmium::apply(reader, loc, collector, mp.handler([&collector](osmium::memory::Buffer&& buffer) {
            osmium::apply(buffer, collector);
        }));
        reader.close();
    } catch(const std::exception& e) {
        fprintf(stderr, "[maptile] read error: %s\n", e.what());
        return 2;
    }
    fprintf(stderr, "[maptile] OSM read: lines=%zu areas=%zu labels=%zu pts=%zu strings=%zuB (%.1fs, rss %.0f MiB)\n",
            store.lines.size(), store.areas.size(), store.labels.size(), store.pts.size(), store.strings.blob.size(),
            seconds_since(t0), max_rss_mib());

    {
        const auto tm     = Clock::now();
        const auto merged = maptile::merge_lines(store);
        fprintf(stderr, "[maptile] merged %zu ways into neighbours: lines=%zu (%.1fs, rss %.0f MiB)\n", merged,
                store.lines.size(), seconds_since(tm), max_rss_mib());
    }

    for(const auto& w : waters) {
        const auto n = maptile::read_water_polygons(store, w, has_bbox ? &bbox : nullptr);
        if(n < 0) {
            return 2;
        }
        fprintf(stderr, "[maptile] water polygons %s: %ld (areas now %zu)\n", w.c_str(), n, store.areas.size());
    }

    // ---- extent ----
    auto extent = maptile::Rect();
    if(has_bbox) {
        extent = store.clip;
    } else {
        for(const auto& p : store.pts) {
            extent.add(maptile::to_pt(p));
        }
        for(const auto& l : store.labels) {
            extent.add(maptile::to_pt(l.pos));
        }
    }
    if(!extent.valid()) {
        fprintf(stderr, "[maptile] no data\n");
        return 2;
    }

    // ---- write: header, level headers, levels, strings ----
    const auto  tmp = output + ".tmp";
    auto* const f   = fopen(tmp.c_str(), "wb");
    if(f == nullptr) {
        fprintf(stderr, "[maptile] cannot open %s\n", tmp.c_str());
        return 3;
    }
    auto hdr        = nmap::FileHeader{};
    hdr.magic       = nmap::magic;
    hdr.version     = nmap::version;
    hdr.header_size = sizeof(nmap::FileHeader);
    hdr.level_count = uint32_t(levels.size());
    hdr.level_off   = sizeof(nmap::FileHeader);
    hdr.minx        = extent.minx;
    hdr.miny        = extent.miny;
    hdr.maxx        = extent.maxx;
    hdr.maxy        = extent.maxy;
    auto lhdrs      = std::vector<nmap::LevelHeader>(levels.size());
    auto ok         = fwrite(&hdr, sizeof(hdr), 1, f) == 1 && fwrite(lhdrs.data(), sizeof(nmap::LevelHeader), lhdrs.size(), f) == lhdrs.size();

    auto tiler  = maptile::Tiler(store, extent, f);
    auto coarse = maptile::Store();
    for(auto i = size_t(0); ok && i < levels.size(); i += 1) {
        const auto tl = Clock::now();
        auto       st = maptile::Tiler::Stats();
        if(i == coarse_from) {
            coarse = maptile::coarse_lines(store, int(i), maptile::line_max_level);
            maptile::merge_lines(coarse);
        }
        ok = tiler.build_level(levels[i], int(i), i >= coarse_from ? coarse : store, lhdrs[i], st);
        fprintf(stderr, "[maptile] level %zu [%g,%g) m/px: %ux%u grid, %lu tiles, lines=%lu (%lu pts), area verts=%lu, labels=%lu, %.1f MiB (%.1fs, rss %.0f MiB)\n",
                i, levels[i].min_mpp, levels[i].max_mpp, lhdrs[i].cols, lhdrs[i].rows, st.tiles, st.lines, st.line_pts,
                st.area_pts, st.labels, st.bytes / 1048576.0, seconds_since(tl), max_rss_mib());
    }
    if(ok) {
        hdr.string_off = uint64_t(ftello(f));
        hdr.string_len = store.strings.blob.size();
        ok             = fwrite(store.strings.blob.data(), 1, store.strings.blob.size(), f) == store.strings.blob.size();
    }
    ok = ok && fseeko(f, 0, SEEK_SET) == 0 && fwrite(&hdr, sizeof(hdr), 1, f) == 1 &&
         fwrite(lhdrs.data(), sizeof(nmap::LevelHeader), lhdrs.size(), f) == lhdrs.size();
    ok = ok && fflush(f) == 0 && fsync(fileno(f)) == 0;
    ok = (fclose(f) == 0) && ok;
    if(!ok || rename(tmp.c_str(), output.c_str()) != 0) {
        fprintf(stderr, "[maptile] write failed: %s\n", std::strerror(errno));
        unlink(tmp.c_str());
        return 3;
    }
    fprintf(stderr, "[maptile] wrote %s (%.1fs total, peak rss %.0f MiB)\n", output.c_str(), seconds_since(t0), max_rss_mib());
    return 0;
}
