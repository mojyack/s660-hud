#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <unordered_map>
#include <vector>

#include <geos_c.h>

#include "../../../src/nav/map/format.hpp"
#include "collector.hpp"
#include "geometry.hpp"

// Builds one level of detail at a time (simplify -> clip to tiles -> quantize)
// and streams it to the output file, so only one level's tiles are in memory.

namespace maptile {

struct LevelSpec {
    float  min_mpp; // ground m/px range served by this level
    float  max_mpp;
    double tile_size;  // mercator meters
    double tol;        // Douglas-Peucker tolerance, ground meters
    double min_area;   // drop areas / holes whose bbox is smaller (ground m^2)
    double label_len;  // min simplified length (ground m) of a road for a road label
    double label_step; // spacing (ground m) of repeated labels along a long road
    double minor_len;  // drop minor roads shorter than this (ground m) on this level
};

// ---- per-feature level rules (index into the level list: 0 = most detail) ----
inline auto line_max_level(const RawLine& l) -> int {
    const auto link = (l.flags & nmap::line_link) != 0;
    switch(l.kind) {
    case LineKind::motorway:
    case LineKind::trunk:
        return link ? 3 : 5;
    case LineKind::primary:
        return link ? 2 : 4;
    case LineKind::secondary:
        return link ? 2 : 4;
    case LineKind::tertiary:
        return link ? 0 : 3;
    case LineKind::minor:
        // residential streets are the bulk of a city's vertices: only up to 6.5 m/px
        return l.sub == LineSub::residential ? 1 : 2;
    case LineKind::service:
        return 0;
    case LineKind::rail:
        return l.sub == LineSub::tram ? 2 : 4;
    case LineKind::river:
        return l.sub == LineSub::canal ? 2 : 4;
    default:
        return -1;
    }
}

struct RoadLabelRule {
    int ref_level, ref_rank;   // route-number shield
    int name_level, name_rank; // road name
};

inline auto road_label_rule(const LineKind k) -> RoadLabelRule {
    switch(k) {
    case LineKind::motorway:
        return {4, 3, 4, 4};
    case LineKind::trunk:
        return {4, 4, 2, 8};
    case LineKind::primary:
        return {3, 5, 2, 8};
    case LineKind::secondary:
        return {2, 6, 2, 9};
    case LineKind::tertiary:
        return {0, 7, 2, 9};
    case LineKind::minor:
        return {-1, 0, 0, 10};
    default:
        return {-1, 0, -1, 0};
    }
}

struct Tiler {
    struct Tile {
        std::vector<nmap::Pt16>     area_pts[size_t(AreaKind::count)];
        std::vector<nmap::LineRec>  lines;
        std::vector<nmap::Pt16>     line_pts;
        std::vector<nmap::LabelRec> labels;
    };

    const Store&        store;
    const Store*        lsrc = &store; // where this level's lines come from
    Rect                extent;        // mercator
    FILE*               out  = nullptr;
    GEOSContextHandle_t geos = GEOS_init_r();

    // current level
    LevelSpec                         spec;
    int                               level_index = 0;
    double                            gx0 = 0, gy0 = 0, S = 1;
    int64_t                           cols = 0, rows = 0;
    std::unordered_map<int64_t, Tile> tiles;

    // scratch
    std::vector<Pt>              scratch_in, scratch_out, piece, clip_a, clip_b, tris;
    std::vector<std::vector<Pt>> rings;

    struct Stats {
        uint64_t tiles = 0, lines = 0, line_pts = 0, area_pts = 0, labels = 0, bytes = 0;
    };

    auto tile_of(const Pt p, int64_t& c, int64_t& r) const -> void {
        c = int64_t(std::floor((p.x - gx0) / S));
        r = int64_t(std::floor((p.y - gy0) / S));
    }

    auto in_grid(const int64_t c, const int64_t r) const -> bool {
        return c >= 0 && r >= 0 && c < cols && r < rows;
    }

    auto tile_rect(const int64_t c, const int64_t r) const -> Rect {
        return Rect{gx0 + c * S, gy0 + r * S, gx0 + (c + 1) * S, gy0 + (r + 1) * S};
    }

    auto quantize(const Pt p, const int64_t c, const int64_t r) const -> nmap::Pt16 {
        const auto qx = std::lround((p.x - (gx0 + c * S)) / S * nmap::tile_extent);
        const auto qy = std::lround((p.y - (gy0 + r * S)) / S * nmap::tile_extent);
        return nmap::Pt16{int16_t(std::clamp(qx, 0l, long(nmap::tile_extent))), int16_t(std::clamp(qy, 0l, long(nmap::tile_extent)))};
    }

    auto tile(const int64_t c, const int64_t r) -> Tile& {
        return tiles[r * cols + c];
    }

    // mercator stretch at a mercator y
    static auto stretch(const double merc_y) -> double {
        return mapns::merc_scale(mapns::to_latlon(mapns::MercPt{0, merc_y}).lat);
    }

    auto load(const Store& src, const uint64_t first, const uint32_t count, std::vector<Pt>& dst) const -> void {
        dst.resize(count);
        for(auto i = uint32_t(0); i < count; i += 1) {
            dst[i] = to_pt(src.pts[first + i]);
        }
    }

    auto flush_piece(const RawLine& l, const int64_t c, const int64_t r) -> void {
        if(piece.size() < 2 || !in_grid(c, r)) {
            return;
        }
        auto&      t     = tile(c, r);
        const auto first = t.line_pts.size();
        for(const auto& p : piece) {
            const auto q = quantize(p, c, r);
            if(t.line_pts.size() > first && t.line_pts.back().x == q.x && t.line_pts.back().y == q.y) {
                continue;
            }
            t.line_pts.push_back(q);
        }
        const auto n = t.line_pts.size() - first;
        if(n < 2) {
            t.line_pts.resize(first);
            return;
        }
        t.lines.push_back(nmap::LineRec{uint8_t(l.kind), l.flags, l.lanes, l.layer, l.name, l.ref, uint32_t(first), uint32_t(n)});
    }

    // split a polyline at tile edges; each piece goes to the tile it lies in
    auto add_line(const RawLine& l, const std::vector<Pt>& p) -> void {
        auto cur_c = int64_t(-1), cur_r = int64_t(-1);
        auto ts = std::vector<double>();
        piece.clear();
        for(auto i = size_t(1); i < p.size(); i += 1) {
            const auto a  = p[i - 1];
            const auto b  = p[i];
            const auto dx = b.x - a.x;
            const auto dy = b.y - a.y;
            ts.clear();
            ts.push_back(0);
            ts.push_back(1);
            if(dx != 0) {
                const auto k0 = std::floor((std::min(a.x, b.x) - gx0) / S) + 1;
                const auto k1 = std::floor((std::max(a.x, b.x) - gx0) / S);
                for(auto k = k0; k <= k1; k += 1) {
                    ts.push_back((gx0 + k * S - a.x) / dx);
                }
            }
            if(dy != 0) {
                const auto k0 = std::floor((std::min(a.y, b.y) - gy0) / S) + 1;
                const auto k1 = std::floor((std::max(a.y, b.y) - gy0) / S);
                for(auto k = k0; k <= k1; k += 1) {
                    ts.push_back((gy0 + k * S - a.y) / dy);
                }
            }
            std::sort(ts.begin(), ts.end());
            for(auto j = size_t(1); j < ts.size(); j += 1) {
                const auto t0 = std::clamp(ts[j - 1], 0.0, 1.0);
                const auto t1 = std::clamp(ts[j], 0.0, 1.0);
                if(t1 <= t0) {
                    continue;
                }
                const auto tm = (t0 + t1) / 2;
                auto       c = int64_t(0), r = int64_t(0);
                tile_of(Pt{a.x + dx * tm, a.y + dy * tm}, c, r);
                const auto pa = Pt{a.x + dx * t0, a.y + dy * t0};
                const auto pb = Pt{a.x + dx * t1, a.y + dy * t1};
                if(c != cur_c || r != cur_r) {
                    flush_piece(l, cur_c, cur_r);
                    piece.clear();
                    piece.push_back(pa);
                    cur_c = c;
                    cur_r = r;
                }
                piece.push_back(pb);
            }
        }
        flush_piece(l, cur_c, cur_r);
    }

    // min_dist: mercator m; a label with the same (kind, text) closer than
    // this in the same tile is not repeated (0 = once per tile)
    auto add_label(const LabelKind kind, const int rank, const uint8_t sub, const Pt p, const uint32_t name, const double min_dist = 0) -> void {
        auto c = int64_t(0), r = int64_t(0);
        tile_of(p, c, r);
        if(!in_grid(c, r) || name == nmap::no_string) {
            return;
        }
        auto&      t  = tile(c, r);
        const auto q  = quantize(p, c, r);
        const auto md = min_dist > 0 ? min_dist / S * nmap::tile_extent : 1e9;
        for(auto& e : t.labels) {
            if(e.name == name && e.kind == uint8_t(kind) && std::hypot(double(e.x - q.x), double(e.y - q.y)) < md) {
                if(rank < e.rank) {
                    e.rank = uint8_t(rank);
                }
                return;
            }
        }
        t.labels.push_back(nmap::LabelRec{uint8_t(kind), uint8_t(rank), q.x, q.y, sub, 0, name});
    }

    auto emit_tri(const Pt a, const Pt b, const Pt c, const AreaKind kind) -> void {
        auto r = Rect();
        r.add(a);
        r.add(b);
        r.add(c);
        auto c0 = int64_t(0), r0 = int64_t(0), c1 = int64_t(0), r1 = int64_t(0);
        tile_of(Pt{r.minx, r.miny}, c0, r0);
        tile_of(Pt{r.maxx, r.maxy}, c1, r1);
        c0 = std::max<int64_t>(c0, 0);
        r0 = std::max<int64_t>(r0, 0);
        c1 = std::min<int64_t>(c1, cols - 1);
        r1 = std::min<int64_t>(r1, rows - 1);
        for(auto ty = r0; ty <= r1; ty += 1) {
            for(auto tx = c0; tx <= c1; tx += 1) {
                clip_a        = {a, b, c};
                const auto tr = tile_rect(tx, ty);
                if(!(r.minx >= tr.minx && r.maxx <= tr.maxx && r.miny >= tr.miny && r.maxy <= tr.maxy)) {
                    clip_convex(clip_a, tr, clip_b);
                }
                if(clip_a.size() < 3) {
                    continue;
                }
                auto&      dst = tile(tx, ty).area_pts[size_t(kind)];
                const auto q0  = quantize(clip_a[0], tx, ty);
                for(auto i = size_t(1); i + 1 < clip_a.size(); i += 1) {
                    const auto q1 = quantize(clip_a[i], tx, ty);
                    const auto q2 = quantize(clip_a[i + 1], tx, ty);
                    // drop triangles that collapsed under quantization
                    const auto cross = int64_t(q1.x - q0.x) * (q2.y - q0.y) - int64_t(q1.y - q0.y) * (q2.x - q0.x);
                    if(cross == 0) {
                        continue;
                    }
                    dst.push_back(q0);
                    dst.push_back(q1);
                    dst.push_back(q2);
                }
            }
        }
    }

    // GEOS polygon from rings (mercator); caller destroys
    auto make_geos_polygon(const std::vector<std::vector<Pt>>& rs) -> GEOSGeometry* {
        auto lin = std::vector<GEOSGeometry*>();
        for(const auto& r : rs) {
            auto* const seq = GEOSCoordSeq_create_r(geos, uint32_t(r.size() + 1), 2);
            for(auto i = size_t(0); i <= r.size(); i += 1) {
                const auto& p = r[i % r.size()];
                GEOSCoordSeq_setXY_r(geos, seq, uint32_t(i), p.x, p.y);
            }
            auto* const ring = GEOSGeom_createLinearRing_r(geos, seq);
            if(ring == nullptr) {
                for(auto* const g : lin) {
                    GEOSGeom_destroy_r(geos, g);
                }
                return nullptr;
            }
            lin.push_back(ring);
        }
        return GEOSGeom_createPolygon_r(geos, lin[0], lin.size() > 1 ? lin.data() + 1 : nullptr, uint32_t(lin.size() - 1));
    }

    auto geos_ring(const GEOSGeometry* const ring, std::vector<Pt>& dst) -> void {
        dst.clear();
        const auto* const seq = GEOSGeom_getCoordSeq_r(geos, ring);
        auto              n   = 0u;
        GEOSCoordSeq_getSize_r(geos, seq, &n);
        for(auto i = 0u; i + 1 < n; i += 1) { // drop the closing point
            auto x = 0.0, y = 0.0;
            GEOSCoordSeq_getXY_r(geos, seq, i, &x, &y);
            dst.push_back(Pt{x, y});
        }
    }

    auto emit_geos_polygon(const GEOSGeometry* const poly, const AreaKind kind, const double st) -> void {
        rings.clear();
        auto& outer = rings.emplace_back();
        geos_ring(GEOSGetExteriorRing_r(geos, poly), outer);
        if(outer.size() < 3) {
            return;
        }
        const auto nh = GEOSGetNumInteriorRings_r(geos, poly);
        for(auto i = 0; i < nh; i += 1) {
            geos_ring(GEOSGetInteriorRingN_r(geos, poly, i), scratch_out);
            const auto bb = bounds_of(scratch_out);
            if(scratch_out.size() >= 3 && bb.width() * bb.height() / (st * st) >= spec.min_area) {
                rings.push_back(scratch_out);
            }
        }
        tris.clear();
        triangulate(rings, tris);
        for(auto i = size_t(0); i + 2 < tris.size(); i += 3) {
            emit_tri(tris[i], tris[i + 1], tris[i + 2], kind);
        }
    }

    // Simplification of areas goes through GEOS TopologyPreserveSimplify: plain
    // Douglas-Peucker on sea polygons with hundreds of island holes produces
    // self-intersections that make earcut take forever.
    auto build_areas() -> void {
        for(const auto& a : store.areas) {
            rings.clear();
            auto st = 1.0;
            for(auto i = uint32_t(0); i < a.ring_count; i += 1) {
                const auto& rr = store.rings[a.ring_first + i];
                load(store, rr.first, rr.count, scratch_in);
                if(i == 0) {
                    st = stretch(scratch_in[0].y);
                }
                const auto bb = bounds_of(scratch_in);
                if(bb.width() * bb.height() / (st * st) < spec.min_area) {
                    if(i == 0) {
                        break; // outer ring too small: drop the whole polygon
                    }
                    continue;
                }
                if(scratch_in.size() >= 2 && scratch_in.front().x == scratch_in.back().x && scratch_in.front().y == scratch_in.back().y) {
                    scratch_in.pop_back();
                }
                if(scratch_in.size() >= 3) {
                    rings.push_back(scratch_in);
                } else if(i == 0) {
                    break;
                }
            }
            if(rings.empty()) {
                continue;
            }
            auto* const poly = make_geos_polygon(rings);
            if(poly == nullptr) {
                continue;
            }
            auto* const simp = GEOSTopologyPreserveSimplify_r(geos, poly, spec.tol * st);
            GEOSGeom_destroy_r(geos, poly);
            if(simp == nullptr) {
                continue;
            }
            const auto type = GEOSGeomTypeId_r(geos, simp);
            if(type == GEOS_POLYGON) {
                emit_geos_polygon(simp, a.kind, st);
            } else if(type == GEOS_MULTIPOLYGON) {
                for(auto i = 0; i < GEOSGetNumGeometries_r(geos, simp); i += 1) {
                    emit_geos_polygon(GEOSGetGeometryN_r(geos, simp, i), a.kind, st);
                }
            }
            GEOSGeom_destroy_r(geos, simp);
        }
    }

    auto build_lines() -> void {
        for(const auto& l : lsrc->lines) {
            if(line_max_level(l) < level_index) {
                continue;
            }
            load(*lsrc, l.first, l.count, scratch_in);
            const auto st = stretch(scratch_in[0].y);
            simplify(scratch_in.data(), scratch_in.size(), spec.tol * st, scratch_out);
            if(scratch_out.size() < 2) {
                continue;
            }
            if(l.kind == LineKind::minor && polyline_length(scratch_out) < spec.minor_len * st) {
                continue;
            }
            add_line(l, scratch_out);

            if(!nmap::is_road(l.kind)) {
                continue;
            }
            const auto rule = road_label_rule(l.kind);
            const auto link = (l.flags & nmap::line_link) != 0;
            if(link || (rule.ref_level < level_index && rule.name_level < level_index)) {
                continue;
            }
            const auto len = polyline_length(scratch_out);
            if(len / st < spec.label_len) {
                continue;
            }
            // one label in the middle, more every label_step on long roads
            const auto step = spec.label_step * st;
            const auto n    = std::max<int64_t>(1, int64_t(len / step));
            const auto off  = (len - double(n - 1) * step) / 2;
            for(auto i = int64_t(0); i < n; i += 1) {
                const auto at = polyline_at(scratch_out, off + double(i) * step);
                if(rule.ref_level >= level_index && l.ref != nmap::no_string) {
                    add_label(LabelKind::road_ref, rule.ref_rank, uint8_t(l.kind), at, l.ref, step / 2);
                } else if(rule.name_level >= level_index && l.name != nmap::no_string) {
                    add_label(LabelKind::road_name, rule.name_rank, uint8_t(l.kind), at, l.name, step / 2);
                }
            }
        }
    }

    auto build_labels() -> void {
        for(const auto& la : store.labels) {
            if(la.max_level >= level_index) {
                // both carriageways of a junction often carry the name: once per 120 m
                add_label(la.kind, la.rank, 0, to_pt(la.pos), la.name, la.kind == LabelKind::junction ? 120.0 * stretch(to_pt(la.pos).y) : 0.0);
            }
        }
    }

    auto tell() const -> uint64_t {
        return uint64_t(ftello(out));
    }

    auto write(const void* const p, const size_t n) -> bool {
        return n == 0 || fwrite(p, 1, n, out) == n;
    }

    template <class T>
    auto write_vec(const std::vector<T>& v) -> bool {
        return write(v.data(), v.size() * sizeof(T));
    }

    Tiler(const Store& s, const Rect& ext, FILE* const f)
        : store(s),
          extent(ext),
          out(f) {}

    Tiler(const Tiler&) = delete;
    ~Tiler() {
        GEOS_finish_r(geos);
    }

    // build `spec` as level `index` and append it at the current file
    // position; fills `hdr`.
    // lines_from: alternative line set for this level (e.g. re-merged for
    // coarse levels); areas, labels and strings always come from the main store
    auto build_level(const LevelSpec& sp, const int level_no, const Store& lines_from, nmap::LevelHeader& hdr, Stats& stats) -> bool {
        lsrc        = &lines_from;
        spec        = sp;
        level_index = level_no;
        S           = sp.tile_size;
        gx0         = std::floor(extent.minx / S) * S;
        gy0         = std::floor(extent.miny / S) * S;
        cols        = std::max<int64_t>(1, int64_t(std::ceil((extent.maxx - gx0) / S)));
        rows        = std::max<int64_t>(1, int64_t(std::ceil((extent.maxy - gy0) / S)));
        tiles.clear();

        build_areas();
        build_lines();
        build_labels();

        hdr           = nmap::LevelHeader{};
        hdr.min_mpp   = sp.min_mpp;
        hdr.max_mpp   = sp.max_mpp;
        hdr.tile_size = S;
        hdr.grid_x0   = gx0;
        hdr.grid_y0   = gy0;
        hdr.cols      = uint32_t(cols);
        hdr.rows      = uint32_t(rows);
        hdr.index_off = tell();

        auto index = std::vector<nmap::TileEntry>(size_t(cols * rows), nmap::TileEntry{0, 0, 0});
        if(!write_vec(index)) {
            return false;
        }
        auto keys = std::vector<int64_t>();
        keys.reserve(tiles.size());
        for(const auto& [k, t] : tiles) {
            keys.push_back(k);
        }
        std::sort(keys.begin(), keys.end());

        auto areas = std::vector<nmap::AreaRec>();
        for(const auto k : keys) {
            auto& t = tiles[k];
            areas.clear();
            auto area_total = uint32_t(0);
            for(auto i = size_t(0); i < size_t(AreaKind::count); i += 1) {
                if(!t.area_pts[i].empty()) {
                    areas.push_back(nmap::AreaRec{uint8_t(i), {0, 0, 0}, area_total, uint32_t(t.area_pts[i].size())});
                    area_total += uint32_t(t.area_pts[i].size());
                }
            }
            // line points follow the area points in the tile's point pool
            for(auto& l : t.lines) {
                l.first += area_total;
            }
            std::stable_sort(t.lines.begin(), t.lines.end(), [](const nmap::LineRec& a, const nmap::LineRec& b) {
                return a.kind != b.kind ? a.kind < b.kind : a.layer < b.layer;
            });
            std::stable_sort(t.labels.begin(), t.labels.end(), [](const nmap::LabelRec& a, const nmap::LabelRec& b) {
                return a.rank < b.rank;
            });
            const auto th = nmap::TileHeader{uint32_t(areas.size()), uint32_t(t.lines.size()), uint32_t(t.labels.size()),
                                             area_total + uint32_t(t.line_pts.size())};
            if(th.area_count == 0 && th.line_count == 0 && th.label_count == 0) {
                continue;
            }
            auto& e = index[size_t(k)];
            e.off   = tell();
            auto ok = write(&th, sizeof(th)) && write_vec(areas) && write_vec(t.lines) && write_vec(t.labels);
            for(auto i = size_t(0); i < size_t(AreaKind::count); i += 1) {
                ok = ok && write_vec(t.area_pts[i]);
            }
            ok = ok && write_vec(t.line_pts);
            if(!ok) {
                return false;
            }
            e.size = uint32_t(tell() - e.off);
            stats.tiles += 1;
            stats.lines += t.lines.size();
            stats.line_pts += t.line_pts.size();
            stats.area_pts += area_total;
            stats.labels += t.labels.size();
            stats.bytes += e.size;
            hdr.tile_count += 1;
            t = Tile(); // release memory as we go
        }
        tiles.clear();

        // patch the index in place
        const auto end = tell();
        if(fseeko(out, off_t(hdr.index_off), SEEK_SET) != 0 || !write_vec(index) || fseeko(out, off_t(end), SEEK_SET) != 0) {
            return false;
        }
        stats.bytes += index.size() * sizeof(nmap::TileEntry);
        return true;
    }
};

} // namespace maptile
