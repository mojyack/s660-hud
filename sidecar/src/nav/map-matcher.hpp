#pragma once
#include <array>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

#include "nav-types.hpp"

// Road distances from the matched position to a few points (enforcement points
// in free mode, docs/enforcement.md): each point is snapped to the roads within
// snap_m of it, and the network distance from the match to there is measured
// by the same bounded Dijkstra as the transitions (no U-turn), up to `limit_m`.
struct MatchTargets {
    static constexpr size_t max    = 8;
    static constexpr auto   snap_m = 30.0;
    struct Target {
        uint32_t id = 0;
        LatLon   pos;
    };
    std::array<Target, max> v;
    size_t                  n       = 0;
    double                  limit_m = 0;
};

struct TargetDist {
    uint32_t id      = 0;
    double   road_m  = -1; // < 0: not reachable within limit_m
    double   bearing = 0;  // road direction (direction of travel) at the point
};

// Online map matching (nav-roadmap.md Phase 4): which road the vehicle is on.
// The matcher (valhalla-matcher.cpp, in libsidecar-valhalla.so) runs an HMM
// over the candidate edges of Valhalla's graph near each fix and reports the
// best state of the newest column (filtering, no lag).
struct MatchResult {
    bool        valid = false;
    double      time  = 0;      // Fix::time of the fix it was computed for
    LatLon      fix_pos;        // that fix's position
    LatLon      pos;            // matched point on the road
    double      bearing    = 0; // road direction there (direction of travel)
    double      dist_m     = 0; // fix -> matched point
    uint64_t    edge_id    = 0; // valhalla GraphId value of the directed edge
    uint64_t    way_id     = 0; // OSM way
    int         road_class = 0; // valhalla RoadClass (0 motorway .. 7 service/other)
    int         speed_kmh  = 0; // speed limit, else Valhalla's speed of the edge
    std::string name;           // road name ("" if none)
    int         breaks = 0;     // HMM restarts so far (no candidate / unreachable)
    // the MatchTargets given with the fix (from `pos`); only when valid
    std::array<TargetDist, MatchTargets::max> targets;
    size_t                                    n_targets = 0;
};

// synchronous: one fix in, the current match out (call from one thread only).
// The targets are measured only when the fix makes a new column (moved 10 m).
struct Matcher {
    virtual auto match(const Fix& fix, const MatchTargets& targets = {}) -> MatchResult = 0;
    virtual ~Matcher()                                                                  = default;
};

// entry point of libsidecar-valhalla.so (valhalla-matcher.cpp); config: valhalla.json
extern "C" auto sidecar_valhalla_matcher(const char* config) -> Matcher*;

// Runs the module's Matcher on its own thread: post() every frame, the thread
// matches the newest fix whenever it is free; take() hands over a new result.
struct MatchWorker {
    std::thread             thread;
    std::mutex              mutex;
    std::condition_variable cv;
    std::optional<Fix>      in;
    MatchTargets            targets; // with `in`
    MatchResult             out;
    uint64_t                seq  = 0; // out's number (under mutex)
    uint64_t                seen = 0; // main thread: last seq taken
    bool                    quit = false;

    auto start(std::string config) -> void;
    auto post(const Fix& fix, const MatchTargets& targets = {}) -> void;
    // the result if one arrived since the last call (copies only then)
    auto take() -> std::optional<MatchResult>;
    auto stop() -> void;

    ~MatchWorker() {
        stop();
    }
};
