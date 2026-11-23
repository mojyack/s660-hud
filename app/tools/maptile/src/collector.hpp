#pragma once
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <osmium/handler.hpp>
#include <osmium/osm/node.hpp>
#include <osmium/osm/way.hpp>

#include "geometry.hpp"
#include "map/format.hpp"
#include "map/projection.hpp"

// Raw feature model collected from the PBF (coordinates already projected to
// mercator meters). One pass with osmium; coastline ways are kept as segments
// and stitched into land rings afterwards.

namespace maptile {

using nmap::AreaKind;
using nmap::LabelKind;
using nmap::LineKind;
using nmap::RoadFlag;
using nmap::RoadKind;

struct RawRoad {
    RoadKind        kind;
    uint8_t         flags;
    uint16_t        lanes;
    std::string     name;
    std::vector<Pt> pts;
};

struct RawLine {
    LineKind        kind;
    std::string     name;
    std::vector<Pt> pts;
};

struct RawArea {
    AreaKind        kind;
    std::vector<Pt> ring;
};

struct RawLabel {
    LabelKind kind;
    uint8_t   rank;
    std::string name;
    Pt          pos;
};

struct CoastSeg {
    int64_t         first = 0;
    int64_t         last  = 0;
    std::vector<Pt> pts;
};

inline auto classify_road(const char* const hw, bool* const is_link) -> RoadKind {
    *is_link = false;
    const auto eq = [&](const char* s) { return std::strcmp(hw, s) == 0; };
    if(eq("motorway") || eq("motorway_link")) {
        *is_link = eq("motorway_link");
        return RoadKind::motorway;
    }
    if(eq("trunk") || eq("trunk_link")) {
        *is_link = eq("trunk_link");
        return RoadKind::trunk;
    }
    if(eq("primary") || eq("primary_link")) {
        *is_link = eq("primary_link");
        return RoadKind::primary;
    }
    if(eq("secondary") || eq("secondary_link")) {
        *is_link = eq("secondary_link");
        return RoadKind::secondary;
    }
    if(eq("tertiary") || eq("tertiary_link")) {
        *is_link = eq("tertiary_link");
        return RoadKind::tertiary;
    }
    if(eq("unclassified") || eq("residential") || eq("living_street") || eq("road")) {
        return RoadKind::residential;
    }
    if(eq("service")) {
        return RoadKind::service;
    }
    return RoadKind::count; // not a car road we map
}

class Collector : public osmium::handler::Handler {
  public:
    std::vector<RawRoad>  roads;
    std::vector<RawLine>  lines;
    std::vector<RawArea>  areas;
    std::vector<RawLabel> labels;
    std::vector<CoastSeg> coast;

  private:
    static auto way_points(const osmium::Way& w) -> std::vector<Pt> {
        auto pts = std::vector<Pt>();
        pts.reserve(w.nodes().size());
        for(const auto& n : w.nodes()) {
            if(n.location().valid()) {
                pts.push_back(mapns::to_merc(LatLon{n.location().lat(), n.location().lon()}));
            }
        }
        return pts;
    }

    static auto is_closed(const osmium::Way& w) -> bool {
        return w.nodes().size() >= 4 && w.nodes().front().ref() == w.nodes().back().ref();
    }

  public:
    auto node(const osmium::Node& n) -> void {
        const auto& t     = n.tags();
        const auto  name  = t.get_value_by_key("name:ja", t.get_value_by_key("name", nullptr));
        if(name == nullptr || name[0] == 0) {
            return;
        }
        const auto place   = t.get_value_by_key("place", nullptr);
        const auto railway = t.get_value_by_key("railway", nullptr);
        auto       kind    = LabelKind::count;
        auto       rank    = uint8_t(9);
        if(place != nullptr) {
            if(std::strcmp(place, "city") == 0) {
                kind = LabelKind::city;
                rank = 0;
            } else if(std::strcmp(place, "town") == 0) {
                kind = LabelKind::town;
                rank = 2;
            } else if(std::strcmp(place, "village") == 0) {
                kind = LabelKind::village;
                rank = 4;
            } else if(std::strcmp(place, "suburb") == 0) {
                kind = LabelKind::suburb;
                rank = 5;
            }
        } else if(railway != nullptr && (std::strcmp(railway, "station") == 0 || std::strcmp(railway, "halt") == 0)) {
            kind = LabelKind::station;
            rank = std::strcmp(railway, "station") == 0 ? 3 : 6;
        }
        if(kind == LabelKind::count) {
            return;
        }
        if(!n.location().valid()) {
            return;
        }
        labels.push_back(RawLabel{kind, rank, name, mapns::to_merc(LatLon{n.location().lat(), n.location().lon()})});
    }

    auto way(const osmium::Way& w) -> void {
        const auto& t = w.tags();

        if(const auto hw = t.get_value_by_key("highway", nullptr); hw != nullptr) {
            auto       is_link = false;
            const auto kind    = classify_road(hw, &is_link);
            if(kind == RoadKind::count) {
                return;
            }
            auto pts = way_points(w);
            if(pts.size() < 2) {
                return;
            }
            auto flags = uint8_t(is_link ? uint8_t(RoadFlag::link) : 0);
            if(const auto ow = t.get_value_by_key("oneway", nullptr); ow != nullptr && (std::strcmp(ow, "yes") == 0 || std::strcmp(ow, "1") == 0 || std::strcmp(ow, "true") == 0)) {
                flags |= uint8_t(RoadFlag::oneway);
            }
            if(const auto br = t.get_value_by_key("bridge", nullptr); br != nullptr && std::strcmp(br, "no") != 0) {
                flags |= uint8_t(RoadFlag::bridge);
            }
            if(const auto tu = t.get_value_by_key("tunnel", nullptr); tu != nullptr && std::strcmp(tu, "no") != 0) {
                flags |= uint8_t(RoadFlag::tunnel);
            }
            if(const auto to = t.get_value_by_key("toll", nullptr); to != nullptr && std::strcmp(to, "no") != 0) {
                flags |= uint8_t(RoadFlag::toll);
            }
            auto lanes = uint16_t(0);
            if(const auto la = t.get_value_by_key("lanes", nullptr); la != nullptr) {
                lanes = uint16_t(std::atoi(la));
            }
            const auto nm = t.get_value_by_key("name:ja", t.get_value_by_key("name", nullptr));
            roads.push_back(RawRoad{kind, flags, lanes, nm != nullptr ? nm : "", std::move(pts)});
            return;
        }

        if(const auto rw = t.get_value_by_key("railway", nullptr); rw != nullptr && (std::strcmp(rw, "rail") == 0 || std::strcmp(rw, "light_rail") == 0 || std::strcmp(rw, "narrow_gauge") == 0)) {
            auto pts = way_points(w);
            if(pts.size() >= 2) {
                lines.push_back(RawLine{LineKind::rail, "", std::move(pts)});
            }
            return;
        }

        if(const auto nat = t.get_value_by_key("natural", nullptr); nat != nullptr && std::strcmp(nat, "coastline") == 0) {
            auto pts = way_points(w);
            if(pts.size() >= 2) {
                coast.push_back(CoastSeg{int64_t(w.nodes().front().ref()), int64_t(w.nodes().back().ref()), std::move(pts)});
            }
            return;
        }

        // water areas (closed ways only; multipolygon water is left for later)
        const auto nat = t.get_value_by_key("natural", nullptr);
        const auto wat = t.get_value_by_key("water", nullptr);
        const auto wwy = t.get_value_by_key("waterway", nullptr);
        const auto lu  = t.get_value_by_key("landuse", nullptr);
        const auto is_water_area =
            (nat != nullptr && std::strcmp(nat, "water") == 0) ||
            wat != nullptr ||
            (wwy != nullptr && std::strcmp(wwy, "riverbank") == 0) ||
            (lu != nullptr && (std::strcmp(lu, "reservoir") == 0 || std::strcmp(lu, "basin") == 0));
        if(is_water_area && is_closed(w)) {
            auto pts = way_points(w);
            if(pts.size() >= 4) {
                areas.push_back(RawArea{AreaKind::water, std::move(pts)});
            }
            return;
        }

        // river / canal centerlines (not riverbank)
        if(wwy != nullptr && (std::strcmp(wwy, "river") == 0 || std::strcmp(wwy, "canal") == 0)) {
            auto pts = way_points(w);
            if(pts.size() >= 2) {
                lines.push_back(RawLine{LineKind::river, "", std::move(pts)});
            }
            return;
        }
    }
};

} // namespace maptile
