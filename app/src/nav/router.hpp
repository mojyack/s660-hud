#pragma once
#include "nav-types.hpp"

// Route search. The app uses ValhallaRouter (valhalla-router.hpp, libvalhalla);
// StubRouter (an L-shaped fake route) remains for tests without tiles. The
// search itself must not block the render loop (§2-3), so the app runs solve()
// on a coop::Thread (App::router_task).

// Synchronous solver. solve() runs on the router thread and may take a while.
struct Router {
    virtual auto solve(const RouteRequest& req) -> Route = 0;
    virtual ~Router()                                    = default;
};

// A straight-line stand-in: two to a handful of shape points from `from` to `to`,
// a start/turn/destination maneuver set. Used until libvalhalla is wired in.
struct StubRouter final : Router {
    auto solve(const RouteRequest& req) -> Route override;
};
