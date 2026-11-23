#include "router.hpp"

#include "geo.hpp"

auto StubRouter::solve(const RouteRequest& req) -> Route {
    auto route = Route{};
    route.options = req.options;

    // A straight line split into a few points so curve handling downstream has
    // something to chew on. One synthetic "turn" in the middle lets the UI /
    // guidance / enlarged-panel paths be exercised before Valhalla is wired in.
    constexpr auto n = 8;
    for(auto i = 0; i <= n; i += 1) {
        route.shape.push_back(geo::lerp(req.from, req.to, double(i) / n));
    }
    route.length_m   = geo::polyline_length_m(route.shape);
    route.duration_s = route.length_m / 13.9; // ~50 km/h

    route.maneuvers.push_back(Maneuver{
        .type        = ManeuverType::start,
        .dir         = TurnDir::straight,
        .shape_index = 0,
        .length_m    = route.length_m / 2,
        .road_name   = "(stub road)",
        .toward      = "",
        .is_highway  = false,
    });
    route.maneuvers.push_back(Maneuver{
        .type        = ManeuverType::turn,
        .dir         = TurnDir::right,
        .shape_index = n / 2,
        .length_m    = route.length_m / 2,
        .road_name   = "(stub road 2)",
        .toward      = "(stub)",
        .is_highway  = false,
    });
    route.maneuvers.push_back(Maneuver{
        .type        = ManeuverType::destination,
        .dir         = TurnDir::none,
        .shape_index = route.shape.size() - 1,
        .length_m    = 0,
        .road_name   = "",
        .toward      = "",
        .is_highway  = false,
    });
    return route;
}

auto RouterService::start(std::unique_ptr<Router> r) -> void {
    router = std::move(r);
    worker = std::thread([this] { run(); });
}

auto RouterService::stop() -> void {
    {
        auto lock = std::unique_lock(mtx);
        if(stop_flag) {
            return;
        }
        stop_flag = true;
    }
    cv.notify_all();
    if(worker.joinable()) {
        worker.join();
    }
}

auto RouterService::request(const LatLon from, const LatLon to, const SearchOptions opts) -> uint64_t {
    const auto id = latest_id.fetch_add(1) + 1;
    {
        auto lock = std::unique_lock(mtx);
        pending   = RouteRequest{from, to, opts, id};
    }
    cv.notify_one();
    return id;
}

auto RouterService::poll() -> std::optional<Route> {
    auto lock = std::unique_lock(mtx);
    if(result.has_value() && result_id == latest_id.load()) {
        auto out = std::move(result);
        result.reset();
        return out;
    }
    // a stale result (a newer request was made) is simply discarded
    if(result.has_value()) {
        result.reset();
    }
    return std::nullopt;
}

auto RouterService::run() -> void {
    for(;;) {
        auto req = RouteRequest{};
        {
            auto lock = std::unique_lock(mtx);
            cv.wait(lock, [this] { return stop_flag || pending.has_value(); });
            if(stop_flag) {
                return;
            }
            req = *pending;
            pending.reset();
            busy.store(true);
        }
        auto route = router->solve(req);
        {
            auto lock = std::unique_lock(mtx);
            result    = std::move(route);
            result_id = req.id;
            busy.store(false);
        }
    }
}
