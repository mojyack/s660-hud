#pragma once
#include <memory>
#include <mutex>
#include <string>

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

// ValhallaRouter (valhalla-router.hpp) lives in libsidecar-valhalla.so next to
// the executable: libvalhalla and its ~90 shared libraries took ~2 s to load
// on a cold Zero 2W before main(), which delayed the first frame. This loads
// the module on first use (or earlier, from preload() after the first frame).
struct ModuleRouter final : Router {
    std::string             config;
    std::unique_ptr<Router> real;
    std::string             error;
    std::once_flag          loaded;

    // dlopen the module on a background thread, so the first search does not wait for it
    static auto preload() -> void;

    explicit ModuleRouter(std::string config)
        : config(std::move(config)) {}
    auto solve(const RouteRequest& req) -> Route override;
};

// a symbol of libsidecar-valhalla.so (dlopen on first use); null and `error` on failure
auto valhalla_module_symbol(const char* name, std::string& error) -> void*;

// A straight-line stand-in: two to a handful of shape points from `from` to `to`,
// a start/turn/destination maneuver set. Used until libvalhalla is wired in.
struct StubRouter final : Router {
    auto solve(const RouteRequest& req) -> Route override;
};
