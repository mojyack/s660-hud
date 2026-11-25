#pragma once
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <osmium/handler.hpp>
#include <osmium/osm/area.hpp>
#include <osmium/osm/node.hpp>
#include <osmium/osm/way.hpp>

#include "../../../src/nav/map/format.hpp"
#include "../../../src/nav/map/projection.hpp"
#include "geometry.hpp"

// Raw feature store, filled from the PBF (and the water polygon shapefile).
// Coordinates are already projected to mercator and kept as int32 decimeters
// (WPt) in flat pools, so even all of Japan stays within a few GB.

namespace maptile {

using nmap::AreaKind;
using nmap::LabelKind;
using nmap::LineKind;

constexpr auto world_unit = 0.1; // meters per WPt unit

struct WPt {
    int32_t x;
    int32_t y;
};

inline auto to_wpt(const double lat, const double lon) -> WPt {
    const auto m = mapns::to_merc(LatLon{lat, lon});
    return WPt{int32_t(std::lround(m.x / world_unit)), int32_t(std::lround(m.y / world_unit))};
}

inline auto to_pt(const WPt w) -> Pt {
    return Pt{w.x * world_unit, w.y * world_unit};
}

// sub-classes that change which levels a line appears on
enum class LineSub : uint8_t {
    none = 0,
    canal,
    tram,
    residential, // minor roads other than unclassified: residential, living_street, road
};

struct RawLine {
    LineKind kind;
    uint8_t  flags;
    uint8_t  lanes;
    uint8_t  layer;
    LineSub  sub;
    uint32_t name;
    uint32_t ref;
    uint64_t first;
    uint32_t count;
};

struct RawRing {
    uint64_t first;
    uint32_t count;
};

struct RawArea {
    AreaKind kind;
    uint64_t ring_first; // rings[ring_first] is the outer ring, the rest holes
    uint32_t ring_count;
};

// place / station label. `max_level` = the coarsest level it appears on.
struct RawLabel {
    LabelKind kind;
    uint8_t   rank;
    uint8_t   max_level;
    WPt       pos;
    uint32_t  name;
};

struct Strings {
    std::unordered_map<std::string, uint32_t> index;

    std::string blob;

    auto intern(const std::string_view s) -> uint32_t {
        if(s.empty()) {
            return nmap::no_string;
        }
        const auto key = std::string(s);
        if(const auto it = index.find(key); it != index.end()) {
            return it->second;
        }
        const auto off = uint32_t(blob.size());
        blob.append(s);
        blob.push_back('\0');
        index.emplace(key, off);
        return off;
    }

    auto get(const uint32_t ref) const -> std::string_view {
        if(ref == nmap::no_string) {
            return {};
        }
        return std::string_view(blob.data() + ref);
    }
};

struct Store {
    std::vector<WPt>      pts;
    std::vector<RawLine>  lines;
    std::vector<RawRing>  rings;
    std::vector<RawArea>  areas;
    std::vector<RawLabel> labels;
    Strings               strings;
    Rect                  clip; // mercator; features entirely outside are dropped
    bool                  has_clip = false;

    auto outside(const Rect& r) const -> bool {
        return has_clip && (r.maxx < clip.minx || r.minx > clip.maxx || r.maxy < clip.miny || r.miny > clip.maxy);
    }
};

namespace detail {
inline auto eq(const char* const a, const char* const b) -> bool {
    return a != nullptr && std::strcmp(a, b) == 0;
}

inline auto yes(const char* const v) -> bool {
    return eq(v, "yes") || eq(v, "1") || eq(v, "true");
}

inline auto road_kind(const char* const hw, bool& link) -> int {
    link = false;
    struct M {
        const char* tag;
        LineKind    kind;
        bool        link;
    };
    static constexpr M table[] = {
        {"motorway", LineKind::motorway, false},
        {"motorway_link", LineKind::motorway, true},
        {"trunk", LineKind::trunk, false},
        {"trunk_link", LineKind::trunk, true},
        {"primary", LineKind::primary, false},
        {"primary_link", LineKind::primary, true},
        {"secondary", LineKind::secondary, false},
        {"secondary_link", LineKind::secondary, true},
        {"tertiary", LineKind::tertiary, false},
        {"tertiary_link", LineKind::tertiary, true},
        {"unclassified", LineKind::minor, false},
        {"residential", LineKind::minor, false},
        {"living_street", LineKind::minor, false},
        {"road", LineKind::minor, false},
        {"service", LineKind::service, false},
    };
    for(const auto& m : table) {
        if(std::strcmp(hw, m.tag) == 0) {
            link = m.link;
            return int(m.kind);
        }
    }
    return -1;
}
} // namespace detail

// osmium handler for nodes (labels) and ways (lines). Areas (lakes etc.) come
// from the multipolygon manager's callback, see area().
struct Collector : osmium::handler::Handler {
    Store& store;

    template <class Nodes>
    auto push_points(const Nodes& nodes, uint64_t& first, uint32_t& count) -> bool {
        first     = store.pts.size();
        auto rect = Rect();
        for(const auto& n : nodes) {
            if(!n.location().valid()) {
                continue;
            }
            const auto w = to_wpt(n.location().lat(), n.location().lon());
            if(store.pts.size() > first && store.pts.back().x == w.x && store.pts.back().y == w.y) {
                continue;
            }
            store.pts.push_back(w);
            rect.add(to_pt(w));
        }
        count = uint32_t(store.pts.size() - first);
        if(count < 2 || store.outside(rect)) {
            store.pts.resize(first);
            return false;
        }
        return true;
    }

    auto push_line(const osmium::Way& w, const LineKind kind, const uint8_t flags, const LineSub sub,
                   const char* const name, const char* const ref) -> void {
        auto l = RawLine{kind, flags, 0, 8, sub, nmap::no_string, nmap::no_string, 0, 0};
        if(!push_points(w.nodes(), l.first, l.count)) {
            return;
        }
        const auto& t = w.tags();
        if(const auto la = t.get_value_by_key("lanes"); la != nullptr) {
            l.lanes = uint8_t(std::clamp(std::atoi(la), 0, 255));
        }
        if(const auto ly = t.get_value_by_key("layer"); ly != nullptr) {
            l.layer = uint8_t(std::clamp(std::atoi(ly) + 8, 0, 15));
        }
        l.name = store.strings.intern(name != nullptr ? name : "");
        if(ref != nullptr) {
            // "56;196" -> "56" (concurrent routes: show the first). Only short
            // route numbers make a shield; some ways carry names in ref.
            const auto r = std::string_view(ref).substr(0, std::string_view(ref).find(';'));
            if(r.size() <= 6 && r.find_first_of("0123456789") != std::string_view::npos) {
                l.ref = store.strings.intern(r);
            }
        }
        store.lines.push_back(l);
    }

    Collector(Store& s)
        : store(s) {}

    auto node(const osmium::Node& n) -> void {
        using detail::eq;
        const auto& t    = n.tags();
        const auto  name = t.get_value_by_key("name");
        if(name == nullptr || name[0] == 0 || !n.location().valid()) {
            return;
        }
        auto kind  = LabelKind::count;
        auto rank  = 0;
        auto level = 0;
        if(const auto place = t.get_value_by_key("place"); place != nullptr) {
            // rank: placement priority; level: coarsest level shown on
            struct P {
                const char* tag;
                LabelKind   kind;
                int         rank;
                int         level;
            };
            static constexpr P table[] = {
                {"city", LabelKind::city, 0, 5},
                {"town", LabelKind::town, 1, 5},
                {"village", LabelKind::village, 3, 3},
                {"suburb", LabelKind::suburb, 5, 3},
                {"quarter", LabelKind::suburb, 6, 2},
                {"neighbourhood", LabelKind::suburb, 7, 0},
            };
            for(const auto& p : table) {
                if(std::strcmp(place, p.tag) == 0) {
                    kind  = p.kind;
                    rank  = p.rank;
                    level = p.level;
                }
            }
        } else if(const auto rw = t.get_value_by_key("railway"); eq(rw, "station") || eq(rw, "halt")) {
            if(eq(t.get_value_by_key("station"), "subway")) {
                return;
            }
            kind  = LabelKind::station;
            rank  = eq(rw, "station") ? 2 : 6;
            level = eq(rw, "station") ? 3 : 0;
        } else if(eq(t.get_value_by_key("highway"), "traffic_signals")) {
            // named intersection (交差点名): detailed levels only. Most names end
            // in "交差点", which says nothing on a map: strip it.
            kind                  = LabelKind::junction;
            rank                  = 3;
            level                 = 2;
            auto           s      = std::string(name);
            constexpr auto suffix = std::string_view("交差点");
            if(s.size() > suffix.size() && s.ends_with(suffix)) {
                s.resize(s.size() - suffix.size());
            }
            const auto w = to_wpt(n.location().lat(), n.location().lon());
            auto       r = Rect();
            r.add(to_pt(w));
            if(store.outside(r)) {
                return;
            }
            store.labels.push_back(RawLabel{kind, uint8_t(rank), uint8_t(level), w, store.strings.intern(s)});
            return;
        }
        if(kind == LabelKind::count) {
            return;
        }
        const auto w = to_wpt(n.location().lat(), n.location().lon());
        auto       r = Rect();
        r.add(to_pt(w));
        if(store.outside(r)) {
            return;
        }
        store.labels.push_back(RawLabel{kind, uint8_t(rank), uint8_t(level), w, store.strings.intern(name)});
    }

    auto way(const osmium::Way& w) -> void {
        using detail::eq;
        const auto& t = w.tags();

        if(const auto hw = t.get_value_by_key("highway"); hw != nullptr) {
            auto       link = false;
            const auto k    = detail::road_kind(hw, link);
            if(k < 0 || eq(t.get_value_by_key("area"), "yes")) {
                return;
            }
            const auto kind = LineKind(k);
            if(kind == LineKind::service) {
                // parking aisles / driveways are noise at every scale
                const auto svc = t.get_value_by_key("service");
                if(eq(svc, "parking_aisle") || eq(svc, "driveway") || eq(svc, "drive-through")) {
                    return;
                }
            }
            auto flags = uint8_t(link ? nmap::line_link : 0);
            if(const auto ow = t.get_value_by_key("oneway"); detail::yes(ow) || eq(ow, "-1")) {
                flags |= nmap::line_oneway;
            }
            if(const auto v = t.get_value_by_key("bridge"); v != nullptr && !eq(v, "no")) {
                flags |= nmap::line_bridge;
            }
            if(const auto v = t.get_value_by_key("tunnel"); v != nullptr && !eq(v, "no")) {
                flags |= nmap::line_tunnel;
            }
            if(const auto v = t.get_value_by_key("toll"); v != nullptr && !eq(v, "no")) {
                flags |= nmap::line_toll;
            }
            const auto sub = kind == LineKind::minor && !eq(hw, "unclassified") ? LineSub::residential : LineSub::none;
            push_line(w, kind, flags, sub, t.get_value_by_key("name"), t.get_value_by_key("ref"));
            return;
        }

        if(const auto rw = t.get_value_by_key("railway"); rw != nullptr) {
            const auto main = eq(rw, "rail") || eq(rw, "light_rail") || eq(rw, "narrow_gauge");
            const auto tram = eq(rw, "tram");
            if((!main && !tram) || t.get_value_by_key("service") != nullptr) {
                return; // sidings, yards, spurs, abandoned, platforms...
            }
            auto flags = uint8_t(0);
            if(const auto v = t.get_value_by_key("tunnel"); v != nullptr && !eq(v, "no")) {
                flags |= nmap::line_tunnel;
            }
            if(const auto v = t.get_value_by_key("bridge"); v != nullptr && !eq(v, "no")) {
                flags |= nmap::line_bridge;
            }
            push_line(w, LineKind::rail, flags, tram ? LineSub::tram : LineSub::none, nullptr, nullptr);
            return;
        }

        if(const auto ww = t.get_value_by_key("waterway"); eq(ww, "river") || eq(ww, "canal")) {
            if(const auto v = t.get_value_by_key("tunnel"); v != nullptr && !eq(v, "no")) {
                return; // culverts
            }
            push_line(w, LineKind::river, 0, eq(ww, "canal") ? LineSub::canal : LineSub::none, t.get_value_by_key("name"), nullptr);
            return;
        }
    }

    // assembled multipolygon / closed-way water area
    auto area(const osmium::Area& a) -> void {
        for(const auto& outer : a.outer_rings()) {
            const auto ring_first = store.rings.size();
            auto       ring       = RawRing{};
            if(!push_points(outer, ring.first, ring.count)) {
                continue;
            }
            if(ring.count < 4) {
                store.pts.resize(ring.first);
                continue;
            }
            store.rings.push_back(ring);
            for(const auto& inner : a.inner_rings(outer)) {
                auto hole = RawRing{};
                if(push_points(inner, hole.first, hole.count)) {
                    if(hole.count >= 4) {
                        store.rings.push_back(hole);
                    } else {
                        store.pts.resize(hole.first);
                    }
                }
            }
            store.areas.push_back(RawArea{AreaKind::water, ring_first, uint32_t(store.rings.size() - ring_first)});
        }
    }
};

// tag filter for the areas handed to Collector::area()
inline auto is_water_area(const osmium::TagList& t) -> bool {
    using detail::eq;
    const auto nat = t.get_value_by_key("natural");
    if(eq(nat, "water")) {
        return true;
    }
    if(eq(t.get_value_by_key("waterway"), "riverbank")) {
        return true;
    }
    const auto lu = t.get_value_by_key("landuse");
    return eq(lu, "reservoir") || eq(lu, "basin");
}

} // namespace maptile

namespace maptile {

// Join ways that continue each other with identical attributes (same kind,
// flags, layer, name, ref) into longer polylines. OSM splits roads at every
// bridge / attribute change / junction; fewer, longer lines mean far fewer
// round caps and draw calls in the renderer. Oneway lines are only joined
// head-to-tail; others may be reversed.
// Line set for coarse levels: only lines that reach `min_level`, with the
// bridge / tunnel / layer distinction dropped (invisible at that scale) so
// mountain roads merge across their many tunnels and bridges. Strings are
// shared with the main store (same offsets), areas/labels are not copied.
inline auto coarse_lines(const Store& s, const int min_level, auto&& max_level_of) -> Store {
    auto c = Store();
    for(const auto& l : s.lines) {
        if(max_level_of(l) < min_level) {
            continue;
        }
        auto n  = l;
        n.flags = uint8_t(n.flags & ~(nmap::line_bridge | nmap::line_tunnel));
        n.layer = 8;
        n.first = c.pts.size();
        c.pts.insert(c.pts.end(), s.pts.begin() + int64_t(l.first), s.pts.begin() + int64_t(l.first + l.count));
        c.lines.push_back(n);
    }
    return c;
}

inline auto merge_lines(Store& s) -> size_t {
    const auto key_of = [](const WPt p) -> uint64_t { return (uint64_t(uint32_t(p.x)) << 32) | uint32_t(p.y); };
    const auto same   = [](const RawLine& a, const RawLine& b) {
        return a.kind == b.kind && a.flags == b.flags && a.layer == b.layer && a.sub == b.sub && a.name == b.name && a.ref == b.ref;
    };
    auto ends = std::unordered_multimap<uint64_t, uint32_t>(); // endpoint -> line index
    ends.reserve(s.lines.size() * 2);
    for(auto i = uint32_t(0); i < s.lines.size(); i += 1) {
        const auto& l = s.lines[i];
        ends.emplace(key_of(s.pts[l.first]), i);
        ends.emplace(key_of(s.pts[l.first + l.count - 1]), i);
    }
    auto used      = std::vector<uint8_t>(s.lines.size(), 0);
    auto out_pts   = std::vector<WPt>();
    auto out_lines = std::vector<RawLine>();
    out_pts.reserve(s.pts.size());
    out_lines.reserve(s.lines.size());
    auto chain = std::vector<std::pair<uint32_t, bool>>(); // (line, reversed)

    // find an unused compatible line touching point p; `need_start` (for
    // oneway) restricts to lines that begin (forward walk) / end (backward) at p
    const auto find_next = [&](const RawLine& base, const WPt p, const bool forward, bool& reversed) -> int64_t {
        const auto oneway = (base.flags & nmap::line_oneway) != 0;
        const auto range  = ends.equal_range(key_of(p));
        for(auto it = range.first; it != range.second; ++it) {
            const auto j = it->second;
            if(used[j] || !same(base, s.lines[j])) {
                continue;
            }
            const auto& c        = s.lines[j];
            const auto  at_start = s.pts[c.first].x == p.x && s.pts[c.first].y == p.y;
            const auto  at_end   = s.pts[c.first + c.count - 1].x == p.x && s.pts[c.first + c.count - 1].y == p.y;
            if(forward && at_start) {
                reversed = false;
                return j;
            }
            if(!forward && at_end) {
                reversed = false;
                return j;
            }
            if(!oneway && (at_start || at_end)) {
                reversed = true;
                return j;
            }
        }
        return -1;
    };

    for(auto i = uint32_t(0); i < s.lines.size(); i += 1) {
        if(used[i]) {
            continue;
        }
        used[i]          = 1;
        const auto& base = s.lines[i];
        chain.clear();
        chain.push_back({i, false});
        // walk forward from the end
        auto tail = s.pts[base.first + base.count - 1];
        while(true) {
            auto       rev = false;
            const auto j   = find_next(base, tail, true, rev);
            if(j < 0) {
                break;
            }
            used[j]       = 1;
            const auto& c = s.lines[j];
            chain.push_back({uint32_t(j), rev});
            tail = rev ? s.pts[c.first] : s.pts[c.first + c.count - 1];
        }
        // walk backward from the start
        auto head = s.pts[base.first];
        while(true) {
            auto       rev = false;
            const auto j   = find_next(base, head, false, rev);
            if(j < 0) {
                break;
            }
            used[j]       = 1;
            const auto& c = s.lines[j];
            chain.insert(chain.begin(), {uint32_t(j), rev});
            head = rev ? s.pts[c.first + c.count - 1] : s.pts[c.first];
        }
        auto merged  = base;
        merged.first = out_pts.size();
        for(const auto& [j, rev] : chain) {
            const auto& c = s.lines[j];
            merged.lanes  = std::max(merged.lanes, c.lanes);
            for(auto k = uint32_t(0); k < c.count; k += 1) {
                const auto p = s.pts[c.first + (rev ? c.count - 1 - k : k)];
                if(out_pts.size() > merged.first && out_pts.back().x == p.x && out_pts.back().y == p.y) {
                    continue;
                }
                out_pts.push_back(p);
            }
        }
        merged.count = uint32_t(out_pts.size() - merged.first);
        out_lines.push_back(merged);
    }
    // area rings live in the same pool: copy them over too
    for(auto& r : s.rings) {
        const auto first = out_pts.size();
        out_pts.insert(out_pts.end(), s.pts.begin() + int64_t(r.first), s.pts.begin() + int64_t(r.first + r.count));
        r.first = first;
    }
    const auto before = s.lines.size();
    s.pts.swap(out_pts);
    s.lines.swap(out_lines);
    return before - s.lines.size();
}

} // namespace maptile
