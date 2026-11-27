#pragma once
#include <memory>
#include <string>

#include <boost/property_tree/ptree_fwd.hpp>

#include "router.hpp"

namespace valhalla::tyr {
class actor_t;
}

// valhalla.json as a ptree, tile paths re-pointed at files next to it (also
// used by valhalla-matcher.cpp)
auto valhalla_config(const std::string& path) -> boost::property_tree::ptree;

// Router backed by libvalhalla (task 02's fork, linked statically). One
// tyr::actor_t is created lazily on the first solve() (on the router worker
// thread) and reused; actor_t is not thread-safe, so a ValhallaRouter must only
// be used from one thread at a time (App runs it on its single router thread).
//
// Search conditions (§2-4) map onto the request as:
//   use_tolls == false -> costing_options.auto.exclude_tolls = true
//   winding            -> winding_factor = 1, disable_hierarchy_pruning = true
//   wide               -> wide_factor = 1
// RouteRequest::heading (reroutes) becomes heading / heading_tolerance on the
// origin so the new route continues in the direction of travel.
struct ValhallaRouter final : Router {
    std::string                             config_path;
    std::unique_ptr<valhalla::tyr::actor_t> actor;
    std::string                             init_error;
    bool                                    init_tried = false;
    uint64_t                                solved     = 0;

    auto ensure_actor() -> bool;

    // config: path to valhalla.json (tile_extract / tile_dir are re-pointed at
    // files next to it when present, so a moved data dir still works)
    explicit ValhallaRouter(std::string config);
    ~ValhallaRouter() override;

    // the JSON request sent to Valhalla (exposed for tools / logging)
    static auto build_request(const RouteRequest& req) -> std::string;

    auto solve(const RouteRequest& req) -> Route override;
};
