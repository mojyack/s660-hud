#pragma once
#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>

#include "nav_types.hpp"

// Route search. The app uses ValhallaRouter (valhalla_router.hpp, libvalhalla);
// StubRouter (an L-shaped fake route) remains for tests without tiles. The
// search itself must not block the render loop (§2-3), so it always goes through
// RouterService, which runs the Router on a worker thread and hands the Route
// back to the main loop via poll().

// Synchronous solver. solve() runs on the worker thread and may take a while.
class Router {
  public:
    virtual auto solve(const RouteRequest& req) -> Route = 0;
    virtual ~Router()                                    = default;
};

// A straight-line stand-in: two to a handful of shape points from `from` to `to`,
// a start/turn/destination maneuver set. Used until libvalhalla is wired in.
class StubRouter final : public Router {
  public:
    auto solve(const RouteRequest& req) -> Route override;
};

// Runs a Router on one worker thread. The main loop calls request() (non-blocking)
// and poll() once per frame; poll() returns a Route only when a fresh result for
// the latest request id is ready, so superseded (stale) results are dropped.
class RouterService {
  private:
    std::unique_ptr<Router>  router;
    std::thread              worker;
    std::mutex               mtx;
    std::condition_variable  cv;
    bool                     stop_flag = false;

    std::optional<RouteRequest> pending;     // newest request waiting to run
    std::atomic<uint64_t>       latest_id{0}; // newest request id ever submitted
    std::optional<Route>        result;      // finished route awaiting pickup
    uint64_t                    result_id = 0;
    std::atomic<bool>           busy{false};

    auto run() -> void;

  public:
    auto start(std::unique_ptr<Router> r) -> void;
    auto stop() -> void;

    // submit a search; returns the request id. Supersedes any not-yet-started one.
    // heading: current direction of travel at `from` (reroutes), so the route
    // does not start with a U-turn.
    auto request(LatLon from, LatLon to, SearchOptions opts, std::optional<double> heading = std::nullopt) -> uint64_t;

    // pick up a finished route for the latest request, if any. Non-blocking.
    auto poll() -> std::optional<Route>;

    auto is_busy() const -> bool {
        return busy.load();
    }

    ~RouterService() {
        stop();
    }
};
