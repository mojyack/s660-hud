#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "geo.hpp"

// ---- position (output of PositionSource) ----
struct Fix {
    double time = 0;       // simulation time (seconds) the fix is valid at
    LatLon pos;            // WGS84 lat/lon degrees
    double heading  = 0;   // degrees, north=0, clockwise
    double speed    = 0;   // m/s
    double accuracy = 5.0; // meters (1-sigma); DummyGnss is "perfect"
    bool   valid    = false;
    bool   gnss     = true; // false: the receiver has no fix now (dead reckoning, or standing at the last position)
};

// ---- search conditions (input to Router) ----
// Each toggle is independent (§2-4). winding/wide map onto the forked Valhalla
// AutoCost parameters added in task 02; use_tolls maps onto Valhalla's standard
// toll handling.
struct SearchOptions {
    bool use_tolls = true;  // false => avoid toll roads
    bool winding   = false; // prefer curvy roads (winding_factor)
    bool wide      = false; // prefer wide roads (wide_factor)

    auto operator==(const SearchOptions&) const -> bool = default;
};

// ---- maneuvers (output of Router) ----
enum class ManeuverType {
    start,
    turn, // generic turn
    merge,
    fork,
    roundabout,
    exit, // highway exit / ramp
    destination,
};

enum class TurnDir {
    none,
    slight_left,
    left,
    sharp_left,
    slight_right,
    right,
    sharp_right,
    uturn,
    straight,
};

struct Maneuver {
    ManeuverType type        = ManeuverType::turn;
    TurnDir      dir         = TurnDir::none;
    size_t       shape_index = 0; // index into Route::shape where it happens
    double       length_m    = 0; // length of the leg leading up to it
    std::string  road_name;       // name of the road being entered
    std::string  toward;          // 方面 (direction/destination sign text)
    bool         is_highway = false;
    // --- added by task 05 (ValhallaRouter) ---
    std::string road_ref;            // route number of the road entered ("33", "E11"), if any
    std::string junction;            // 交差点名 (sign junction name), if any
    std::string instruction;         // Valhalla's Japanese instruction text (ja-JP)
    double      after_m     = 0;     // length from this maneuver to the next one
    double      after_s     = 0;     // travel time from this maneuver to the next one
    bool        toll        = false; // the stretch after this maneuver has toll portions
    int         turn_degree = 0;     // Valhalla turn degree (0..359, clockwise)
};

// --- added by task 06 ---
// Is this maneuver announced (SE + enlarge panel)? Turns, forks, merges, ramps,
// roundabouts, U-turns and the destination are; the start and plain
// "continue" / "becomes" (turn + straight, i.e. only the road name changes) are not.
inline auto is_guided(const Maneuver& m) -> bool {
    switch(m.type) {
    case ManeuverType::start:
        return false;
    case ManeuverType::turn:
        return m.dir != TurnDir::straight && m.dir != TurnDir::none;
    default:
        return true;
    }
}

inline auto maneuver_type_name(const ManeuverType t) -> const char* {
    switch(t) {
    case ManeuverType::start:
        return "start";
    case ManeuverType::turn:
        return "turn";
    case ManeuverType::merge:
        return "merge";
    case ManeuverType::fork:
        return "fork";
    case ManeuverType::roundabout:
        return "roundabout";
    case ManeuverType::exit:
        return "exit";
    case ManeuverType::destination:
        return "destination";
    }
    return "?";
}

inline auto turn_dir_name(const TurnDir d) -> const char* {
    switch(d) {
    case TurnDir::none:
        return "none";
    case TurnDir::slight_left:
        return "slight_left";
    case TurnDir::left:
        return "left";
    case TurnDir::sharp_left:
        return "sharp_left";
    case TurnDir::slight_right:
        return "slight_right";
    case TurnDir::right:
        return "right";
    case TurnDir::sharp_right:
        return "sharp_right";
    case TurnDir::uturn:
        return "uturn";
    case TurnDir::straight:
        return "straight";
    }
    return "?";
}

// ---- route (output of Router) ----
struct Route {
    std::vector<LatLon>   shape;     // polyline, WGS84
    std::vector<Maneuver> maneuvers; // in order along the shape
    double                length_m   = 0;
    double                duration_s = 0; // estimated travel time
    SearchOptions         options;        // the options this route was built with
    // --- added by task 05 (ValhallaRouter) ---
    std::vector<float>   speed_mps;     // per shape point: target speed (m/s) of the stretch
                                        // starting at that point (speed limit, else Valhalla's estimate)
    std::vector<uint8_t> road_class;    // per shape point: Valhalla RoadClass (0 motorway .. 7 service_other)
    double               toll_m    = 0; // length on toll roads
    double               highway_m = 0; // length on motorways
    bool                 has_toll  = false;
    double               cost      = 0; // Valhalla cost (for comparisons)
    double               solve_s   = 0; // wall time spent searching
    uint64_t             id        = 0; // request id this route answers
    std::string          error;         // non-empty: the search failed (shape is empty)

    auto empty() const -> bool {
        return shape.size() < 2;
    }
};

struct RouteRequest {
    LatLon                from;
    LatLon                to;
    SearchOptions         options;
    std::optional<double> heading; // current heading (deg) at `from`, for reroutes: avoids U-turns
    uint64_t              id = 0;  // request id, echoed back so stale results can be dropped
};

// ---- guidance (output of RouteTracker) ----
enum class GuidanceKind {
    prenotice, // 予告  (300m / 1km ahead)
    imminent,  // 直前  (100m / 300m ahead)
    pass,      // 通過
    arrive,    // 到着
    reroute,   // リルート要求
    research,  // 道路の外から探し直す（音・通知なし）
};

struct GuidanceEvent {
    GuidanceKind kind;
    double       time;           // sim time it fired
    size_t       maneuver_index; // which maneuver it refers to (if applicable)
    double       dist_m = 0;     // distance along the route to that maneuver when it fired
                                 // (arrive: straight-line distance to the destination)
};

inline auto guidance_kind_name(const GuidanceKind k) -> const char* {
    switch(k) {
    case GuidanceKind::prenotice:
        return "prenotice";
    case GuidanceKind::imminent:
        return "imminent";
    case GuidanceKind::pass:
        return "pass";
    case GuidanceKind::arrive:
        return "arrive";
    case GuidanceKind::reroute:
        return "reroute";
    case GuidanceKind::research:
        return "research";
    }
    return "?";
}

// snapshot of where we are relative to the route (output of RouteTracker)
struct TrackState {
    bool   on_route = true;
    LatLon snapped;                // position snapped onto the route
    double along_m        = 0;     // distance travelled along the route
    double remaining_m    = 0;     // distance to destination
    double eta_s          = -1;    // estimated time to destination (sim seconds from now), <0 while measuring
    size_t next_maneuver  = 0;     // index of the upcoming maneuver
    double dist_to_next_m = 0;     // distance to the next maneuver
    bool   approaching    = false; // within the enlarge threshold (§2-6)
    bool   arrived        = false;
    // --- added by task 06 ---
    double off_route_m = 0;     // distance from the snapped point (m)
    bool   rerouting   = false; // a reroute was requested and no new route arrived yet
    bool   joining     = false; // off the roads: the route starts away from the car ("道路へ出てください")
};
