#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "geo.hpp"

// ---- position (output of PositionSource) ----
struct Fix {
    double time     = 0;   // simulation time (seconds) the fix is valid at
    LatLon pos;            // WGS84 lat/lon degrees
    double heading  = 0;   // degrees, north=0, clockwise
    double speed    = 0;   // m/s
    double accuracy = 5.0; // meters (1-sigma); DummyGnss is "perfect"
    bool   valid    = false;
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
    turn,     // generic turn
    merge,
    fork,
    roundabout,
    exit,     // highway exit / ramp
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
    ManeuverType type       = ManeuverType::turn;
    TurnDir      dir        = TurnDir::none;
    size_t       shape_index = 0;  // index into Route::shape where it happens
    double       length_m    = 0;  // length of the leg leading up to it
    std::string  road_name;        // name of the road being entered
    std::string  toward;           // 方面 (direction/destination sign text)
    bool         is_highway = false;
};

// ---- route (output of Router) ----
struct Route {
    std::vector<LatLon>   shape;      // polyline, WGS84
    std::vector<Maneuver> maneuvers;  // in order along the shape
    double                length_m = 0;
    double                duration_s = 0; // estimated travel time
    SearchOptions         options;        // the options this route was built with

    auto empty() const -> bool {
        return shape.size() < 2;
    }
};

struct RouteRequest {
    LatLon        from;
    LatLon        to;
    SearchOptions options;
    uint64_t      id = 0; // request id, echoed back so stale results can be dropped
};

// ---- guidance (output of RouteTracker) ----
enum class GuidanceKind {
    prenotice, // 予告  (300m / 1km ahead)
    imminent,  // 直前  (100m / 300m ahead)
    pass,      // 通過
    arrive,    // 到着
    reroute,   // リルート要求
};

struct GuidanceEvent {
    GuidanceKind kind;
    double       time;             // sim time it fired
    size_t       maneuver_index;   // which maneuver it refers to (if applicable)
};

// snapshot of where we are relative to the route (output of RouteTracker)
struct TrackState {
    bool   on_route        = true;
    LatLon snapped;                 // position snapped onto the route
    double along_m         = 0;     // distance travelled along the route
    double remaining_m     = 0;     // distance to destination
    double eta_s           = 0;     // estimated time to destination (sim seconds from now)
    size_t next_maneuver   = 0;     // index of the upcoming maneuver
    double dist_to_next_m  = 0;     // distance to the next maneuver
    bool   approaching     = false; // within the enlarge threshold (§2-6)
    bool   arrived         = false;
};
