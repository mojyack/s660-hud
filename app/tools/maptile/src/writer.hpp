#pragma once
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <unordered_map>
#include <vector>

#include "collector.hpp"
#include "geometry.hpp"
#include "map/format.hpp"

namespace maptile {

// Stitch directed coastline segments into closed land rings (OSM coastline is
// directed with land on the left; segments join last-node -> first-node).
inline auto assemble_land(const std::vector<CoastSeg>& coast) -> std::vector<std::vector<Pt>> {
    auto by_first = std::unordered_map<int64_t, std::vector<int>>();
    for(auto i = size_t(0); i < coast.size(); i += 1) {
        by_first[coast[i].first].push_back(int(i));
    }
    auto used  = std::vector<uint8_t>(coast.size(), 0);
    auto rings = std::vector<std::vector<Pt>>();
    for(auto s = size_t(0); s < coast.size(); s += 1) {
        if(used[s]) {
            continue;
        }
        const auto start = coast[s].first;
        auto       ring  = std::vector<Pt>();
        auto       cur   = int(s);
        auto       steps = size_t(0);
        auto       closed = false;
        while(cur >= 0 && !used[cur] && steps <= coast.size()) {
            used[cur] = 1;
            steps += 1;
            const auto& seg = coast[cur];
            for(auto i = size_t(ring.empty() ? 0 : 1); i < seg.pts.size(); i += 1) {
                ring.push_back(seg.pts[i]);
            }
            if(seg.last == start) {
                closed = true;
                break;
            }
            auto next = -1;
            if(const auto it = by_first.find(seg.last); it != by_first.end()) {
                for(const auto c : it->second) {
                    if(!used[c]) {
                        next = c;
                        break;
                    }
                }
            }
            cur = next;
        }
        if(closed && ring.size() >= 3) {
            rings.push_back(std::move(ring));
        }
    }
    return rings;
}

class Writer {
  private:
    std::vector<uint8_t>                     buf;
    std::unordered_map<std::string, uint32_t> strtab;
    std::string                               strblob;

    double origin_x = 0, origin_y = 0;

    auto append(const void* p, const size_t n) -> uint32_t {
        const auto off = uint32_t(buf.size());
        const auto* b  = static_cast<const uint8_t*>(p);
        buf.insert(buf.end(), b, b + n);
        return off;
    }
    template <class T>
    auto append_vec(const std::vector<T>& v, uint32_t* const count) -> uint32_t {
        *count = uint32_t(v.size());
        if(v.empty()) {
            return uint32_t(buf.size());
        }
        return append(v.data(), v.size() * sizeof(T));
    }
    auto align4() -> void {
        while(buf.size() % 4 != 0) {
            buf.push_back(0);
        }
    }

    auto intern(const std::string& s) -> uint32_t {
        if(s.empty()) {
            return 0xffffffffu;
        }
        if(const auto it = strtab.find(s); it != strtab.end()) {
            return it->second;
        }
        const auto off = uint32_t(strblob.size());
        strblob.append(s);
        strblob.push_back('\0');
        strtab.emplace(s, off);
        return off;
    }

    auto qx(const double mx) const -> int32_t {
        return int32_t(std::lround((mx - origin_x) / nmap::kCoordUnit));
    }
    auto qy(const double my) const -> int32_t {
        return int32_t(std::lround((my - origin_y) / nmap::kCoordUnit));
    }

  public:
    struct ZoomSpec {
        float  min_mpp;
        float  max_mpp;
        int    max_road_kind;  // include RoadKind <= this
        double road_tol;       // simplify tolerance (mercator m) for roads/lines
        double area_tol;       // simplify tolerance for area rings
        int    max_label_rank; // include labels with rank <= this
        bool   lines;          // include river/rail lines
        double min_area;       // drop water areas smaller than this (merc m^2)
    };

  private:
    struct Pools {
        std::vector<nmap::Point32> pts;
        std::vector<nmap::Point32> tris;
        std::vector<nmap::Road>    roads;
        std::vector<nmap::Area>    areas;
        std::vector<nmap::Line>    lines;
        std::vector<nmap::Label>   labels;
    };

    auto push_poly(Pools& P, const std::vector<Pt>& pts, nmap::BBox32* const bb) -> std::pair<uint32_t, uint32_t> {
        const auto first = uint32_t(P.pts.size());
        auto       b     = nmap::BBox32{INT32_MAX, INT32_MAX, INT32_MIN, INT32_MIN};
        for(const auto& p : pts) {
            const auto x = qx(p.x);
            const auto y = qy(p.y);
            P.pts.push_back(nmap::Point32{x, y});
            b.minx = std::min(b.minx, x);
            b.miny = std::min(b.miny, y);
            b.maxx = std::max(b.maxx, x);
            b.maxy = std::max(b.maxy, y);
        }
        *bb = b;
        return {first, uint32_t(pts.size())};
    }

    auto build_zoom(const Collector& c, const std::vector<std::vector<Pt>>& land, const ZoomSpec& z) -> Pools {
        auto P = Pools();

        // land fill
        for(const auto& ring : land) {
            auto simp = dp_simplify(ring, z.area_tol);
            if(simp.size() < 3) {
                continue;
            }
            const auto tris = triangulate(simp);
            if(tris.empty()) {
                continue;
            }
            auto a         = nmap::Area{};
            a.kind         = uint8_t(AreaKind::land);
            a.tri_first    = uint32_t(P.tris.size());
            auto b         = nmap::BBox32{INT32_MAX, INT32_MAX, INT32_MIN, INT32_MIN};
            for(const auto& p : tris) {
                const auto x = qx(p.x);
                const auto y = qy(p.y);
                P.tris.push_back(nmap::Point32{x, y});
                b.minx = std::min(b.minx, x);
                b.miny = std::min(b.miny, y);
                b.maxx = std::max(b.maxx, x);
                b.maxy = std::max(b.maxy, y);
            }
            a.tri_count = uint32_t(tris.size());
            a.bbox      = b;
            P.areas.push_back(a);
        }

        // water areas
        for(const auto& wa : c.areas) {
            const auto bb = bbox_of(wa.ring);
            if(bb.width() * bb.height() < z.min_area) {
                continue;
            }
            auto simp = dp_simplify(wa.ring, z.area_tol);
            if(simp.size() < 3) {
                continue;
            }
            const auto tris = triangulate(simp);
            if(tris.empty()) {
                continue;
            }
            auto a      = nmap::Area{};
            a.kind      = uint8_t(AreaKind::water);
            a.tri_first = uint32_t(P.tris.size());
            auto b      = nmap::BBox32{INT32_MAX, INT32_MAX, INT32_MIN, INT32_MIN};
            for(const auto& p : tris) {
                const auto x = qx(p.x);
                const auto y = qy(p.y);
                P.tris.push_back(nmap::Point32{x, y});
                b.minx = std::min(b.minx, x);
                b.miny = std::min(b.miny, y);
                b.maxx = std::max(b.maxx, x);
                b.maxy = std::max(b.maxy, y);
            }
            a.tri_count = uint32_t(tris.size());
            a.bbox      = b;
            P.areas.push_back(a);
        }

        // roads
        for(const auto& r : c.roads) {
            if(int(r.kind) > z.max_road_kind) {
                continue;
            }
            auto simp = dp_simplify(r.pts, z.road_tol);
            if(simp.size() < 2) {
                continue;
            }
            auto       road = nmap::Road{};
            auto       bb   = nmap::BBox32{};
            const auto [first, count] = push_poly(P, simp, &bb);
            road.kind     = uint8_t(r.kind);
            road.flags    = r.flags;
            road.lanes    = r.lanes;
            road.name_ref = intern(r.name);
            road.pt_first = first;
            road.pt_count = count;
            road.bbox     = bb;
            P.roads.push_back(road);
        }

        // lines
        if(z.lines) {
            for(const auto& l : c.lines) {
                auto simp = dp_simplify(l.pts, z.road_tol);
                if(simp.size() < 2) {
                    continue;
                }
                auto       line = nmap::Line{};
                auto       bb   = nmap::BBox32{};
                const auto [first, count] = push_poly(P, simp, &bb);
                line.kind     = uint8_t(l.kind);
                line.name_ref = intern(l.name);
                line.pt_first = first;
                line.pt_count = count;
                line.bbox     = bb;
                P.lines.push_back(line);
            }
        }

        // labels
        for(const auto& la : c.labels) {
            if(la.rank > z.max_label_rank) {
                continue;
            }
            auto lb     = nmap::Label{};
            lb.kind     = uint8_t(la.kind);
            lb.rank     = la.rank;
            lb.name_ref = intern(la.name);
            lb.x        = qx(la.pos.x);
            lb.y        = qy(la.pos.y);
            P.labels.push_back(lb);
        }

        return P;
    }

  public:
    // Build the whole file into memory. Returns the byte buffer.
    auto build(const Collector& c, const std::vector<ZoomSpec>& specs) -> std::vector<uint8_t> {
        // origin / span over all input geometry
        auto gb = DBBox();
        for(const auto& r : c.roads) {
            for(const auto& p : r.pts) {
                gb.add(p);
            }
        }
        for(const auto& s : c.coast) {
            for(const auto& p : s.pts) {
                gb.add(p);
            }
        }
        for(const auto& a : c.areas) {
            for(const auto& p : a.ring) {
                gb.add(p);
            }
        }
        for(const auto& l : c.labels) {
            gb.add(l.pos);
        }
        if(gb.maxx < gb.minx) {
            gb = DBBox{0, 0, 1, 1};
        }
        origin_x = gb.minx;
        origin_y = gb.miny;

        const auto land = assemble_land(c.coast);
        fprintf(stderr, "[maptile] land rings: %zu\n", land.size());

        // build pools for each zoom
        auto pools = std::vector<Pools>();
        for(const auto& z : specs) {
            pools.push_back(build_zoom(c, land, z));
        }

        // ---- serialize ----
        buf.clear();
        const auto zc = uint32_t(specs.size());
        // reserve header + zoom headers
        buf.resize(sizeof(nmap::FileHeader) + zc * sizeof(nmap::ZoomHeader), 0);

        // string blob
        align4();
        const auto string_off = uint32_t(buf.size());
        if(!strblob.empty()) {
            append(strblob.data(), strblob.size());
        }
        const auto string_len = uint32_t(strblob.size());

        auto zheaders = std::vector<nmap::ZoomHeader>(zc);
        for(auto i = uint32_t(0); i < zc; i += 1) {
            auto&      zh = zheaders[i];
            const auto& P = pools[i];
            zh.min_mpp    = specs[i].min_mpp;
            zh.max_mpp    = specs[i].max_mpp;
            align4();
            zh.pt_off    = append_vec(P.pts, &zh.pt_count);
            align4();
            zh.tri_off   = append_vec(P.tris, &zh.tri_count);
            align4();
            zh.road_off  = append_vec(P.roads, &zh.road_count);
            align4();
            zh.area_off  = append_vec(P.areas, &zh.area_count);
            align4();
            zh.line_off  = append_vec(P.lines, &zh.line_count);
            align4();
            zh.label_off = append_vec(P.labels, &zh.label_count);
        }

        // write headers in place
        auto hdr        = nmap::FileHeader{};
        hdr.magic       = nmap::kMagic;
        hdr.version     = nmap::kVersion;
        hdr.origin_x    = origin_x;
        hdr.origin_y    = origin_y;
        hdr.span_x      = gb.width();
        hdr.span_y      = gb.height();
        hdr.zoom_count  = zc;
        hdr.zoom_off    = uint32_t(sizeof(nmap::FileHeader));
        hdr.string_off  = string_off;
        hdr.string_len  = string_len;
        std::memcpy(buf.data(), &hdr, sizeof(hdr));
        std::memcpy(buf.data() + sizeof(nmap::FileHeader), zheaders.data(), zc * sizeof(nmap::ZoomHeader));

        return buf;
    }
};

} // namespace maptile
